// SPDX-License-Identifier: MIT
// M5c: FFmpeg (switch-ffmpeg) MediaCodec bridge for jni_fake on Nintendo Switch.
// Decodes H.264 / VP8 / VP9 frames (e.g. view_splash_h264.usm, view_title_h264.usm) to YUV420P.

#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MC_OUT_CAP 16

typedef struct {
    AVCodecContext* ctx;
    AVPacket*       pkt;
    AVFrame*        out_q[MC_OUT_CAP];
    int             out_head;
    int             out_tail;
    int             out_count;
    bool            sent_eos;
    bool            reached_eof;
    int             pkts_in;
    int             frames_out;

    struct SwsContext* sws;
    int                sws_w, sws_h, sws_fmt;

    uint8_t* plane_buf[4][3];
    size_t   plane_cap[4][3];
    int      next_slot;
} McDecoder;

static void copy_plane(uint8_t* dst, int dst_stride, const uint8_t* src, int src_stride, int w, int h) {
    if (!dst || !src || w <= 0 || h <= 0) return;
    for (int y = 0; y < h; y++) {
        memcpy(dst + (size_t)y * (size_t)dst_stride, src + (size_t)y * (size_t)src_stride, (size_t)w);
    }
}

static void drain_frames(McDecoder* d) {
    while (d->out_count < MC_OUT_CAP) {
        AVFrame* f = av_frame_alloc();
        if (!f) break;
        int r = avcodec_receive_frame(d->ctx, f);
        if (r == 0) {
            d->out_q[d->out_tail] = f;
            d->out_tail = (d->out_tail + 1) % MC_OUT_CAP;
            d->out_count++;
        } else {
            av_frame_free(&f);
            if (r == AVERROR_EOF) d->reached_eof = true;
            break;
        }
    }
}

void* nx_mc_create(const char* mime) {
    if (!mime) return NULL;
    enum AVCodecID id = AV_CODEC_ID_NONE;
    if (!strcmp(mime, "video/avc")) id = AV_CODEC_ID_H264;
    else if (!strcmp(mime, "video/x-vnd.on2.vp8")) id = AV_CODEC_ID_VP8;
    else if (!strcmp(mime, "video/x-vnd.on2.vp9")) id = AV_CODEC_ID_VP9;
    if (id == AV_CODEC_ID_NONE) return NULL;

    const AVCodec* codec = avcodec_find_decoder(id);
    if (!codec) return NULL;

    McDecoder* d = (McDecoder*)calloc(1, sizeof *d);
    if (!d) return NULL;
    d->ctx = avcodec_alloc_context3(codec);
    d->pkt = av_packet_alloc();
    if (!d->ctx || !d->pkt) goto fail;
    d->ctx->thread_count = 2; // leave 1 core free for Unity render thread
    if (avcodec_open2(d->ctx, codec, NULL) < 0) goto fail;

    printf("m5-media: created switch-ffmpeg decoder for %s\n", mime);
    fflush(stdout);
    return d;
fail:
    if (d->pkt) av_packet_free(&d->pkt);
    if (d->ctx) avcodec_free_context(&d->ctx);
    free(d);
    return NULL;
}

int32_t nx_mc_configure(void* decoder, int32_t width, int32_t height) {
    (void)decoder;
    printf("m5-media: configure(%dx%d)\n", (int)width, (int)height);
    fflush(stdout);
    return 0;
}

int32_t nx_mc_queue_input(void* decoder, const uint8_t* data, size_t len, int64_t pts_us, int32_t flags) {
    McDecoder* d = (McDecoder*)decoder;
    if (!d || !d->ctx) return -1;
    drain_frames(d);

    if ((flags & 4) && len == 0) {
        if (!d->sent_eos) {
            d->sent_eos = true;
            avcodec_send_packet(d->ctx, NULL);
            printf("m5-media: EOS sent (pkts_in=%d, queued_out=%d)\n", d->pkts_in, d->out_count);
            fflush(stdout);
        }
        drain_frames(d);
        return 0;
    }
    if (!data && len > 0) return -1;

    av_packet_unref(d->pkt);
    if (av_new_packet(d->pkt, (int)len) < 0) return -1;
    if (len > 0) memcpy(d->pkt->data, data, len);
    d->pkt->pts = pts_us;
    d->pkt->dts = pts_us;

    int r = avcodec_send_packet(d->ctx, d->pkt);
    if (r == AVERROR(EAGAIN)) {
        drain_frames(d);
        r = avcodec_send_packet(d->ctx, d->pkt);
    }
    av_packet_unref(d->pkt);

    if (r == 0) {
        d->pkts_in++;
        if (d->pkts_in == 1) {
            printf("m5-media: first pkt accepted (size=%zu, pts=%lld, flags=%d)\n",
                   len, (long long)pts_us, (int)flags);
            fflush(stdout);
        }
        drain_frames(d);
        if (flags & 4) {
            d->sent_eos = true;
            avcodec_send_packet(d->ctx, NULL);
            drain_frames(d);
        }
        return (d->out_count >= MC_OUT_CAP - 4) ? 1 : 0;
    }
    return -1;
}

int32_t nx_mc_dequeue_output(
    void*     decoder,
    uint8_t** out_planes,
    int32_t*  out_strides,
    int32_t*  out_sizes,
    int32_t*  out_width,
    int32_t*  out_height,
    int64_t*  out_pts_us
) {
    McDecoder* d = (McDecoder*)decoder;
    if (!d || !d->ctx) return -1;
    drain_frames(d);

    if (d->out_count == 0) {
        if (d->reached_eof) {
            printf("m5-media: returning EOS (frames_out=%d)\n", d->frames_out);
            fflush(stdout);
            for (int i = 0; i < 3; i++) {
                if (out_planes) out_planes[i] = NULL;
                if (out_strides) out_strides[i] = 0;
                if (out_sizes) out_sizes[i] = 0;
            }
            if (out_pts_us) *out_pts_us = 0;
            return 0;
        }
        return -1;
    }

    AVFrame* f = d->out_q[d->out_head];
    d->out_q[d->out_head] = NULL;
    d->out_head = (d->out_head + 1) % MC_OUT_CAP;
    d->out_count--;

    int w = f->width;
    int h = f->height;
    int cw = w / 2;
    int ch = h / 2;
    int64_t pts = f->pts != AV_NOPTS_VALUE ? f->pts : f->best_effort_timestamp;
    if (pts == AV_NOPTS_VALUE) pts = 0;

    int slot = d->next_slot;
    d->next_slot = (d->next_slot + 1) & 3;
    size_t req[3] = { (size_t)w * (size_t)h, (size_t)cw * (size_t)ch, (size_t)cw * (size_t)ch };
    for (int p = 0; p < 3; p++) {
        if (d->plane_cap[slot][p] < req[p]) {
            uint8_t* nb = (uint8_t*)realloc(d->plane_buf[slot][p], req[p] ? req[p] : 1);
            if (!nb) {
                av_frame_free(&f);
                return -1;
            }
            d->plane_buf[slot][p] = nb;
            d->plane_cap[slot][p] = req[p];
        }
    }

    if (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P) {
        copy_plane(d->plane_buf[slot][0], w, f->data[0], f->linesize[0], w, h);
        copy_plane(d->plane_buf[slot][1], cw, f->data[1], f->linesize[1], cw, ch);
        copy_plane(d->plane_buf[slot][2], cw, f->data[2], f->linesize[2], cw, ch);
    } else {
        if (!d->sws || d->sws_w != w || d->sws_h != h || d->sws_fmt != f->format) {
            if (d->sws) sws_freeContext(d->sws);
            d->sws = sws_getContext(w, h, (enum AVPixelFormat)f->format, w, h, AV_PIX_FMT_YUV420P,
                                    SWS_BILINEAR, NULL, NULL, NULL);
            d->sws_w = w;
            d->sws_h = h;
            d->sws_fmt = f->format;
        }
        if (d->sws) {
            uint8_t* dst_planes[4] = { d->plane_buf[slot][0], d->plane_buf[slot][1], d->plane_buf[slot][2], NULL };
            int dst_lines[4] = { w, cw, cw, 0 };
            sws_scale(d->sws, (const uint8_t* const*)f->data, f->linesize, 0, h, dst_planes, dst_lines);
        }
    }

    if (out_planes) {
        out_planes[0] = d->plane_buf[slot][0];
        out_planes[1] = d->plane_buf[slot][1];
        out_planes[2] = d->plane_buf[slot][2];
    }
    if (out_strides) {
        out_strides[0] = w;
        out_strides[1] = cw;
        out_strides[2] = cw;
    }
    if (out_sizes) {
        out_sizes[0] = (int32_t)req[0];
        out_sizes[1] = (int32_t)req[1];
        out_sizes[2] = (int32_t)req[2];
    }
    if (out_width) *out_width = w;
    if (out_height) *out_height = h;
    if (out_pts_us) *out_pts_us = pts;

    d->frames_out++;
    if (d->frames_out == 1) {
        printf("m5-media: first frame decoded (%dx%d fmt=%d pts=%lld)\n", w, h, f->format, (long long)pts);
        fflush(stdout);
    }
    av_frame_free(&f);
    return 1;
}

void nx_mc_release_frame(void* decoder, int32_t frame_index) {
    (void)decoder;
    (void)frame_index;
}

void nx_mc_destroy(void* decoder) {
    McDecoder* d = (McDecoder*)decoder;
    if (!d) return;
    while (d->out_count > 0) {
        av_frame_free(&d->out_q[d->out_head]);
        d->out_head = (d->out_head + 1) % MC_OUT_CAP;
        d->out_count--;
    }
    if (d->sws) sws_freeContext(d->sws);
    for (int s = 0; s < 4; s++)
        for (int p = 0; p < 3; p++) free(d->plane_buf[s][p]);
    if (d->pkt) av_packet_free(&d->pkt);
    if (d->ctx) avcodec_free_context(&d->ctx);
    free(d);
}
