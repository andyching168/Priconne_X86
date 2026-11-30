//! MediaCodec / MediaFormat / Image / MediaCodecInfo / Range FFmpeg bridge.

use alloc::boxed::Box;
use alloc::collections::BTreeMap;
use alloc::ffi::CString;
use alloc::string::{String, ToString};
use alloc::sync::Arc;
use alloc::vec;
use alloc::vec::Vec;
use core::any::Any;
use core::ffi::c_void;

use crate::registry::ClassRegistry;
use crate::types::*;
use crate::JniRuntime;

const INPUT_POOL_COUNT: usize = 4;
const INPUT_BUF_SIZE: usize = 1024 * 1024; // 1 MB per slot

pub const INFO_TRY_AGAIN_LATER: i32 = -1;
pub const INFO_OUTPUT_FORMAT_CHANGED: i32 = -2;
pub const INFO_OUTPUT_BUFFERS_CHANGED: i32 = -3;
pub const BUFFER_FLAG_CODEC_CONFIG: i32 = 2;
pub const BUFFER_FLAG_END_OF_STREAM: i32 = 4;
pub const COLOR_FORMAT_YUV420_FLEXIBLE: i32 = 2135033992; // 0x7F420888
const IMAGE_FORMAT_YUV_420_888: i32 = 35;

#[derive(Copy, Clone)]
struct SendVoidPtr(*mut c_void);
unsafe impl Send for SendVoidPtr {}
unsafe impl Sync for SendVoidPtr {}

#[derive(Clone)]
struct OutputFrameSlot {
    planes: [SendPtr; 3],
    strides: [i32; 3],
    sizes: [i32; 3],
    width: i32,
    height: i32,
    pts_us: i64,
}

struct MediaCodecState {
    mime: String,
    name: String,
    decoder: Option<SendVoidPtr>,
    width: i32,
    height: i32,
    format_changed_emitted: bool,
    sent_eos: bool,
    input_backpressure: bool,
    started: bool,
    released: bool,
    input_buffers: Vec<Box<[u8]>>,
    input_in_use: Vec<bool>,
    output_frames: BTreeMap<i32, OutputFrameSlot>,
}

impl MediaCodecState {
    fn new(mime: String, decoder: Option<SendVoidPtr>) -> Self {
        let name = codec_name_for_mime(&mime).to_string();
        let mut input_buffers = Vec::with_capacity(INPUT_POOL_COUNT);
        for _ in 0..INPUT_POOL_COUNT {
            input_buffers.push(vec![0u8; INPUT_BUF_SIZE].into_boxed_slice());
        }
        Self {
            mime,
            name,
            decoder,
            width: 1280,
            height: 720,
            format_changed_emitted: false,
            sent_eos: false,
            input_backpressure: false,
            started: false,
            released: false,
            input_buffers,
            input_in_use: vec![false; INPUT_POOL_COUNT],
            output_frames: BTreeMap::new(),
        }
    }
}

fn codec_name_for_mime(mime: &str) -> &'static str {
    let lower = mime.to_ascii_lowercase();
    if lower.contains("hevc") || lower.contains("h265") {
        "OMX.scarletnx.ffmpeg.hevc.decoder"
    } else if lower.contains("vp9") {
        "OMX.scarletnx.ffmpeg.vp9.decoder"
    } else if lower.contains("vp8") {
        "OMX.scarletnx.ffmpeg.vp8.decoder"
    } else if lower.contains("mp4v") {
        "OMX.scarletnx.ffmpeg.mpeg4.decoder"
    } else {
        "OMX.scarletnx.ffmpeg.avc.decoder"
    }
}

#[derive(Default)]
pub struct MediaFormatState {
    pub mime: String,
    pub ints: BTreeMap<String, i32>,
    pub strings: BTreeMap<String, String>,
}

impl MediaFormatState {
    fn new_video(mime: String, width: i32, height: i32) -> Self {
        let mut ints = BTreeMap::new();
        ints.insert("width".to_string(), width);
        ints.insert("height".to_string(), height);
        ints.insert("color-format".to_string(), COLOR_FORMAT_YUV420_FLEXIBLE);
        ints.insert("stride".to_string(), width);
        ints.insert("slice-height".to_string(), height);
        ints.insert("crop-left".to_string(), 0);
        ints.insert("crop-top".to_string(), 0);
        ints.insert("crop-right".to_string(), (width - 1).max(0));
        ints.insert("crop-bottom".to_string(), (height - 1).max(0));
        let mut strings = BTreeMap::new();
        strings.insert("mime".to_string(), mime.clone());
        Self {
            mime,
            ints,
            strings,
        }
    }

    fn get_integer(&self, key: &str) -> i32 {
        if let Some(&v) = self.ints.get(key) {
            return v;
        }
        match key {
            "color-format" => COLOR_FORMAT_YUV420_FLEXIBLE,
            "stride" => self.ints.get("width").copied().unwrap_or(0),
            "slice-height" => self.ints.get("height").copied().unwrap_or(0),
            "crop-left" | "crop-top" => 0,
            "crop-right" => (self.ints.get("width").copied().unwrap_or(1) - 1).max(0),
            "crop-bottom" => (self.ints.get("height").copied().unwrap_or(1) - 1).max(0),
            _ => 0,
        }
    }
}

#[derive(Default)]
pub struct BufferInfoState {
    pub size: i32,
    pub offset: i32,
    pub presentation_time_us: i64,
    pub flags: i32,
}

#[derive(Clone)]
struct PlaneState {
    ptr: SendPtr,
    size: usize,
    row_stride: i32,
    pixel_stride: i32,
}

struct ImageState {
    planes: [JHandle; 3],
    width: i32,
    height: i32,
    timestamp: i64,
}

enum RangeState {
    Int(i32, i32),
    Double(f64, f64),
}

struct CodecInfoState {
    name: String,
}

/// Access an instance's typed state, initializing it with `T::default()` if the object
/// was created by `AllocObject` with unit `()` state.
fn with_or_init_instance<T: Any + Send + Default + 'static, R>(
    rt: &JniRuntime,
    h: JHandle,
    f: impl FnOnce(&mut T) -> R,
) -> Option<R> {
    let arc = rt.objects.with_object(h, |obj| match obj {
        JObjectData::Instance { state, .. } => Some(Arc::clone(state)),
        _ => None,
    })??;
    let mut guard = arc.lock().ok()?;
    if !guard.is::<T>() {
        *guard = Box::new(T::default());
    }
    let concrete = guard.downcast_mut::<T>()?;
    Some(f(concrete))
}

fn box_integer(rt: &JniRuntime, val: i32) -> JHandle {
    let handler = rt
        .registry
        .read()
        .unwrap()
        .find_method("java/lang/Integer", "valueOf", "(I)Ljava/lang/Integer;", true)
        .map(|m| m.handler);
    if let Some(h) = handler {
        if let Ok(JniRet::Object(obj)) = h(rt, NULL_HANDLE, &[JniArg::Int(val)]) {
            if obj != NULL_HANDLE {
                return obj;
            }
        }
    }
    rt.new_instance("java/lang/Integer", val)
}

fn box_double(rt: &JniRuntime, val: f64) -> JHandle {
    let handler = rt
        .registry
        .read()
        .unwrap()
        .find_method("java/lang/Double", "valueOf", "(D)Ljava/lang/Double;", true)
        .map(|m| m.handler);
    if let Some(h) = handler {
        if let Ok(JniRet::Object(obj)) = h(rt, NULL_HANDLE, &[JniArg::Double(val)]) {
            if obj != NULL_HANDLE {
                return obj;
            }
        }
    }
    rt.new_instance("java/lang/Double", val)
}

// ---------------------------------------------------------------------------
// MediaCodec handlers
// ---------------------------------------------------------------------------

fn mc_create_decoder_by_type(
    rt: &JniRuntime,
    _this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let mime = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_else(|| "video/avc".to_string());

    let cbs = rt.callbacks();
    let decoder = if let Some(cb) = cbs.mc_create {
        let c_mime = CString::new(mime.as_str()).unwrap_or_else(|_| CString::new("video/avc").unwrap());
        let ptr = cb(c_mime.as_ptr());
        if ptr.is_null() {
            None
        } else {
            Some(SendVoidPtr(ptr))
        }
    } else {
        None
    };

    let h = rt.new_instance("android/media/MediaCodec", MediaCodecState::new(mime, decoder));
    Ok(JniRet::Object(h))
}

fn mc_configure(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let fmt_handle = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let (w, h) = rt
        .with_instance::<MediaFormatState, _>(fmt_handle, |f| {
            (f.get_integer("width"), f.get_integer("height"))
        })
        .unwrap_or((1280, 720));

    let width = if w > 0 { w } else { 1280 };
    let height = if h > 0 { h } else { 720 };

    let dec = rt
        .with_instance::<MediaCodecState, _>(this, |st| {
            st.width = width;
            st.height = height;
            st.format_changed_emitted = false;
            st.decoder
        })
        .flatten();

    if let (Some(cb), Some(d)) = (rt.callbacks().mc_configure, dec) {
        let _ = cb(d.0, width, height);
    }

    Ok(JniRet::Void)
}

fn mc_get_name(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let name = rt
        .with_instance::<MediaCodecState, _>(this, |st| st.name.clone())
        .unwrap_or_else(|| "OMX.scarletnx.ffmpeg.avc.decoder".to_string());
    Ok(JniRet::Object(rt.new_string(name)))
}

fn mc_start(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    rt.with_instance::<MediaCodecState, _>(this, |st| {
        st.started = true;
    });
    Ok(JniRet::Void)
}

fn mc_stop(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    rt.with_instance::<MediaCodecState, _>(this, |st| {
        st.started = false;
        st.output_frames.clear();
        for flag in &mut st.input_in_use {
            *flag = false;
        }
    });
    Ok(JniRet::Void)
}

fn mc_flush(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    rt.with_instance::<MediaCodecState, _>(this, |st| {
        st.output_frames.clear();
        for flag in &mut st.input_in_use {
            *flag = false;
        }
    });
    Ok(JniRet::Void)
}

fn mc_release(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let dec = rt
        .with_instance::<MediaCodecState, _>(this, |st| {
            if st.released {
                return None;
            }
            st.released = true;
            st.started = false;
            st.output_frames.clear();
            st.decoder.take()
        })
        .flatten();

    if let (Some(cb), Some(d)) = (rt.callbacks().mc_destroy, dec) {
        cb(d.0);
    }

    Ok(JniRet::Void)
}

fn mc_dequeue_input_buffer(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let idx = rt
        .with_instance::<MediaCodecState, _>(this, |st| {
            if st.input_backpressure {
                return INFO_TRY_AGAIN_LATER;
            }
            for (i, in_use) in st.input_in_use.iter_mut().enumerate() {
                if !*in_use {
                    *in_use = true;
                    return i as i32;
                }
            }
            INFO_TRY_AGAIN_LATER
        })
        .unwrap_or(INFO_TRY_AGAIN_LATER);
    Ok(JniRet::Int(idx))
}

fn mc_get_input_buffer(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let index = args.first().map(|a| a.as_int()).unwrap_or(-1);
    if index < 0 {
        return Ok(JniRet::Object(NULL_HANDLE));
    }
    let ptr_cap = rt
        .with_instance::<MediaCodecState, _>(this, |st| {
            st.input_buffers
                .get_mut(index as usize)
                .map(|b| (b.as_mut_ptr(), b.len()))
        })
        .flatten();

    match ptr_cap {
        Some((ptr, cap)) => Ok(JniRet::Object(rt.new_external_direct_buffer(ptr, cap))),
        None => Ok(JniRet::Object(NULL_HANDLE)),
    }
}

fn mc_queue_input_buffer(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let index = args.first().map(|a| a.as_int()).unwrap_or(-1);
    let offset = args.get(1).map(|a| a.as_int()).unwrap_or(0).max(0) as usize;
    let size = args.get(2).map(|a| a.as_int()).unwrap_or(0).max(0) as usize;
    let pts_us = args.get(3).map(|a| a.as_long()).unwrap_or(0);
    let flags = args.get(4).map(|a| a.as_int()).unwrap_or(0);

    let cbs = rt.callbacks();
    rt.with_instance::<MediaCodecState, _>(this, |st| {
        if index < 0 || (index as usize) >= st.input_buffers.len() {
            return;
        }
        let idx = index as usize;
        if let (Some(cb), Some(dec)) = (cbs.mc_queue_input, st.decoder) {
            let buf = &st.input_buffers[idx];
            let start = offset.min(buf.len());
            let end = start.saturating_add(size).min(buf.len());
            let slice = &buf[start..end];
            let rc = cb(dec.0, slice.as_ptr(), slice.len(), pts_us, flags);
            if rc == 1 {
                st.input_backpressure = true;
            }
        }
        st.input_in_use[idx] = false;
    });

    Ok(JniRet::Void)
}

fn mc_dequeue_output_buffer(
    rt: &JniRuntime,
    this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let info_handle = args.first().map(|a| a.as_handle()).unwrap_or(NULL_HANDLE);
    let cbs = rt.callbacks();

    // Result tuple: (return_idx, Option<(total_size, pts_us)>)
    let outcome = rt.with_instance::<MediaCodecState, _>(this, |st| {
        st.input_backpressure = false;
        if st.sent_eos {
            return (INFO_TRY_AGAIN_LATER, None);
        }
        if !st.format_changed_emitted {
            st.format_changed_emitted = true;
            return (INFO_OUTPUT_FORMAT_CHANGED, None);
        }

        let (cb, dec) = match (cbs.mc_dequeue_output, st.decoder) {
            (Some(cb), Some(dec)) => (cb, dec),
            _ => return (INFO_TRY_AGAIN_LATER, None),
        };

        let mut planes: [*mut u8; 3] = [core::ptr::null_mut(); 3];
        let mut strides: [i32; 3] = [0; 3];
        let mut sizes: [i32; 3] = [0; 3];
        let mut out_w: i32 = st.width;
        let mut out_h: i32 = st.height;
        let mut out_pts: i64 = 0;

        let idx = cb(
            dec.0,
            planes.as_mut_ptr(),
            strides.as_mut_ptr(),
            sizes.as_mut_ptr(),
            &mut out_w,
            &mut out_h,
            &mut out_pts,
        );

        if idx < 0 {
            return (INFO_TRY_AGAIN_LATER, None);
        }

        if out_w > 0 {
            st.width = out_w;
        }
        if out_h > 0 {
            st.height = out_h;
        }

        let total_size = sizes[0].max(0) + sizes[1].max(0) + sizes[2].max(0);
        if total_size == 0 {
            st.sent_eos = true;
        }
        st.output_frames.insert(
            idx,
            OutputFrameSlot {
                planes: [SendPtr(planes[0]), SendPtr(planes[1]), SendPtr(planes[2])],
                strides,
                sizes,
                width: st.width,
                height: st.height,
                pts_us: out_pts,
            },
        );

        (idx, Some((total_size, out_pts)))
    });

    let (ret_idx, info_update) = outcome.unwrap_or((INFO_TRY_AGAIN_LATER, None));
    if let Some((total_size, pts_us)) = info_update {
        if info_handle != NULL_HANDLE {
            with_or_init_instance::<BufferInfoState, _>(rt, info_handle, |bi| {
                bi.offset = 0;
                bi.size = total_size;
                bi.presentation_time_us = pts_us;
                bi.flags = if total_size == 0 { 4 } else { 0 };
            });
        }
    }

    Ok(JniRet::Int(ret_idx))
}

fn mc_get_output_image(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let index = args.first().map(|a| a.as_int()).unwrap_or(-1);
    let slot = rt
        .with_instance::<MediaCodecState, _>(this, |st| st.output_frames.get(&index).cloned())
        .flatten();

    let Some(slot) = slot else {
        return Ok(JniRet::Object(NULL_HANDLE));
    };

    let make_plane = |i: usize| -> JHandle {
        rt.new_instance(
            "android/media/Image$Plane",
            PlaneState {
                ptr: slot.planes[i],
                size: slot.sizes[i].max(0) as usize,
                row_stride: slot.strides[i],
                pixel_stride: 1,
            },
        )
    };

    let planes = [make_plane(0), make_plane(1), make_plane(2)];
    let img = rt.new_instance(
        "android/media/Image",
        ImageState {
            planes,
            width: slot.width,
            height: slot.height,
            timestamp: slot.pts_us,
        },
    );
    Ok(JniRet::Object(img))
}

fn mc_release_output_buffer(
    rt: &JniRuntime,
    this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let index = args.first().map(|a| a.as_int()).unwrap_or(-1);
    let dec = rt
        .with_instance::<MediaCodecState, _>(this, |st| {
            st.output_frames.remove(&index);
            st.decoder
        })
        .flatten();

    if let (Some(cb), Some(d)) = (rt.callbacks().mc_release_frame, dec) {
        cb(d.0, index);
    }

    Ok(JniRet::Void)
}

fn mc_get_output_format(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let (mime, w, h) = rt
        .with_instance::<MediaCodecState, _>(this, |st| (st.mime.clone(), st.width, st.height))
        .unwrap_or_else(|| ("video/avc".to_string(), 1280, 720));

    let fmt = rt.new_instance(
        "android/media/MediaFormat",
        MediaFormatState::new_video(mime, w, h),
    );
    Ok(JniRet::Object(fmt))
}

fn mc_get_codec_info(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let name = rt
        .with_instance::<MediaCodecState, _>(this, |st| st.name.clone())
        .unwrap_or_else(|| "OMX.scarletnx.ffmpeg.avc.decoder".to_string());
    let info = rt.new_instance("android/media/MediaCodecInfo", CodecInfoState { name });
    Ok(JniRet::Object(info))
}

// ---------------------------------------------------------------------------
// MediaFormat handlers
// ---------------------------------------------------------------------------

fn mf_create_video_format(
    rt: &JniRuntime,
    _this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let mime = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_else(|| "video/avc".to_string());
    let width = args.get(1).map(|a| a.as_int()).unwrap_or(1280);
    let height = args.get(2).map(|a| a.as_int()).unwrap_or(720);
    let h = rt.new_instance(
        "android/media/MediaFormat",
        MediaFormatState::new_video(mime, width, height),
    );
    Ok(JniRet::Object(h))
}

fn mf_get_integer(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let key = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let val = with_or_init_instance::<MediaFormatState, _>(rt, this, |st| st.get_integer(&key))
        .unwrap_or(0);
    Ok(JniRet::Int(val))
}

fn mf_set_integer(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let key = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let val = args.get(1).map(|a| a.as_int()).unwrap_or(0);
    with_or_init_instance::<MediaFormatState, _>(rt, this, |st| {
        st.ints.insert(key, val);
    });
    Ok(JniRet::Void)
}

fn mf_contains_key(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let key = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let present = with_or_init_instance::<MediaFormatState, _>(rt, this, |st| {
        st.ints.contains_key(&key) || st.strings.contains_key(&key)
    })
    .unwrap_or(false);
    Ok(JniRet::Bool(present))
}

fn mf_get_string(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let key = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let val = with_or_init_instance::<MediaFormatState, _>(rt, this, |st| {
        st.strings.get(&key).cloned()
    })
    .flatten();
    match val {
        Some(s) => Ok(JniRet::Object(rt.new_string(s))),
        None => Ok(JniRet::Object(NULL_HANDLE)),
    }
}

fn mf_set_string(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let key = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let val = args
        .get(1)
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    with_or_init_instance::<MediaFormatState, _>(rt, this, |st| {
        if key == "mime" {
            st.mime = val.clone();
        }
        st.strings.insert(key, val);
    });
    Ok(JniRet::Void)
}

// ---------------------------------------------------------------------------
// MediaCodec$BufferInfo handlers
// ---------------------------------------------------------------------------

fn bi_init(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    with_or_init_instance::<BufferInfoState, _>(rt, this, |bi| {
        *bi = BufferInfoState::default();
    });
    Ok(JniRet::Void)
}

fn bi_get_size(rt: &JniRuntime, this: JHandle) -> JniResult<JniRet> {
    let v = with_or_init_instance::<BufferInfoState, _>(rt, this, |bi| bi.size).unwrap_or(0);
    Ok(JniRet::Int(v))
}

fn bi_set_size(rt: &JniRuntime, this: JHandle, val: JniArg) -> JniResult<()> {
    with_or_init_instance::<BufferInfoState, _>(rt, this, |bi| {
        bi.size = val.as_int();
    });
    Ok(())
}

fn bi_get_offset(rt: &JniRuntime, this: JHandle) -> JniResult<JniRet> {
    let v = with_or_init_instance::<BufferInfoState, _>(rt, this, |bi| bi.offset).unwrap_or(0);
    Ok(JniRet::Int(v))
}

fn bi_set_offset(rt: &JniRuntime, this: JHandle, val: JniArg) -> JniResult<()> {
    with_or_init_instance::<BufferInfoState, _>(rt, this, |bi| {
        bi.offset = val.as_int();
    });
    Ok(())
}

fn bi_get_pts(rt: &JniRuntime, this: JHandle) -> JniResult<JniRet> {
    let v = with_or_init_instance::<BufferInfoState, _>(rt, this, |bi| bi.presentation_time_us)
        .unwrap_or(0);
    Ok(JniRet::Long(v))
}

fn bi_set_pts(rt: &JniRuntime, this: JHandle, val: JniArg) -> JniResult<()> {
    with_or_init_instance::<BufferInfoState, _>(rt, this, |bi| {
        bi.presentation_time_us = val.as_long();
    });
    Ok(())
}

fn bi_get_flags(rt: &JniRuntime, this: JHandle) -> JniResult<JniRet> {
    let v = with_or_init_instance::<BufferInfoState, _>(rt, this, |bi| bi.flags).unwrap_or(0);
    Ok(JniRet::Int(v))
}

fn bi_set_flags(rt: &JniRuntime, this: JHandle, val: JniArg) -> JniResult<()> {
    with_or_init_instance::<BufferInfoState, _>(rt, this, |bi| {
        bi.flags = val.as_int();
    });
    Ok(())
}

// ---------------------------------------------------------------------------
// MediaCodecInfo / Capabilities / Range / CodecException / Image handlers
// ---------------------------------------------------------------------------

fn mci_get_capabilities_for_type(
    rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let h = rt.new_empty_instance("android/media/MediaCodecInfo$CodecCapabilities");
    Ok(JniRet::Object(h))
}

fn mci_get_name(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let name = rt
        .with_instance::<CodecInfoState, _>(this, |st| st.name.clone())
        .unwrap_or_else(|| "OMX.scarletnx.ffmpeg.avc.decoder".to_string());
    Ok(JniRet::Object(rt.new_string(name)))
}

fn cc_get_video_capabilities(
    rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let h = rt.new_empty_instance("android/media/MediaCodecInfo$VideoCapabilities");
    Ok(JniRet::Object(h))
}

fn vc_get_supported_widths(
    rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let h = rt.new_instance("android/util/Range", RangeState::Int(64, 4096));
    Ok(JniRet::Object(h))
}

fn vc_get_supported_heights(
    rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let h = rt.new_instance("android/util/Range", RangeState::Int(64, 2160));
    Ok(JniRet::Object(h))
}

fn vc_get_supported_frame_rates_for(
    rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let h = rt.new_instance("android/util/Range", RangeState::Double(1.0, 120.0));
    Ok(JniRet::Object(h))
}

fn vc_is_size_supported(
    _rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    Ok(JniRet::Bool(true))
}

fn vc_are_size_and_rate_supported(
    _rt: &JniRuntime,
    _this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    Ok(JniRet::Bool(true))
}

fn range_get_lower(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let val = rt.with_instance::<RangeState, _>(this, |st| match *st {
        RangeState::Int(lo, _) => (Some(lo), None),
        RangeState::Double(lo, _) => (None, Some(lo)),
    });
    let h = match val {
        Some((Some(i), _)) => box_integer(rt, i),
        Some((_, Some(d))) => box_double(rt, d),
        _ => box_integer(rt, 0),
    };
    Ok(JniRet::Object(h))
}

fn range_get_upper(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let val = rt.with_instance::<RangeState, _>(this, |st| match *st {
        RangeState::Int(_, hi) => (Some(hi), None),
        RangeState::Double(_, hi) => (None, Some(hi)),
    });
    let h = match val {
        Some((Some(i), _)) => box_integer(rt, i),
        Some((_, Some(d))) => box_double(rt, d),
        _ => box_integer(rt, 0),
    };
    Ok(JniRet::Object(h))
}

fn ce_is_recoverable(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Bool(false))
}

fn ce_is_transient(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Bool(false))
}

fn ce_get_diagnostic_info(rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Object(rt.new_string("android.media.MediaCodec.error_0")))
}

fn img_get_planes(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let planes = rt
        .with_instance::<ImageState, _>(this, |st| st.planes.to_vec())
        .unwrap_or_default();
    Ok(JniRet::Object(
        rt.new_object_array("android/media/Image$Plane", planes),
    ))
}

fn img_get_width(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let w = rt.with_instance::<ImageState, _>(this, |st| st.width).unwrap_or(0);
    Ok(JniRet::Int(w))
}

fn img_get_height(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let h = rt.with_instance::<ImageState, _>(this, |st| st.height).unwrap_or(0);
    Ok(JniRet::Int(h))
}

fn img_get_format(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Int(IMAGE_FORMAT_YUV_420_888))
}

fn img_get_timestamp(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let ts = rt
        .with_instance::<ImageState, _>(this, |st| st.timestamp)
        .unwrap_or(0);
    Ok(JniRet::Long(ts))
}

fn img_close(_rt: &JniRuntime, _this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    Ok(JniRet::Void)
}

fn plane_get_buffer(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let info = rt.with_instance::<PlaneState, _>(this, |st| (st.ptr, st.size));
    match info {
        Some((ptr, size)) if !ptr.0.is_null() => {
            Ok(JniRet::Object(rt.new_external_direct_buffer(ptr.0, size)))
        }
        Some((_, size)) => Ok(JniRet::Object(rt.new_direct_buffer(vec![0u8; size]))),
        None => Ok(JniRet::Object(NULL_HANDLE)),
    }
}

fn plane_get_row_stride(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let s = rt
        .with_instance::<PlaneState, _>(this, |st| st.row_stride)
        .unwrap_or(0);
    Ok(JniRet::Int(s))
}

fn plane_get_pixel_stride(rt: &JniRuntime, this: JHandle, _args: &[JniArg]) -> JniResult<JniRet> {
    let s = rt
        .with_instance::<PlaneState, _>(this, |st| st.pixel_stride)
        .unwrap_or(1);
    Ok(JniRet::Int(s))
}

// ---------------------------------------------------------------------------
// Fallback boxed Integer / Double (registered only if not already present)
// ---------------------------------------------------------------------------

fn fallback_integer_init(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let v = args.first().map(|a| a.as_int()).unwrap_or(0);
    with_or_init_instance::<i32, _>(rt, this, |st| *st = v);
    Ok(JniRet::Void)
}

fn fallback_integer_value_of(
    rt: &JniRuntime,
    _this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let v = args.first().map(|a| a.as_int()).unwrap_or(0);
    Ok(JniRet::Object(rt.new_instance("java/lang/Integer", v)))
}

fn fallback_integer_int_value(
    rt: &JniRuntime,
    this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let v = rt.with_instance::<i32, _>(this, |st| *st).unwrap_or(0);
    Ok(JniRet::Int(v))
}

fn fallback_integer_parse_int(
    rt: &JniRuntime,
    _this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let s = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let v = s.trim().parse::<i32>().unwrap_or(0);
    Ok(JniRet::Int(v))
}

fn fallback_double_init(rt: &JniRuntime, this: JHandle, args: &[JniArg]) -> JniResult<JniRet> {
    let v = args.first().map(|a| a.as_double()).unwrap_or(0.0);
    with_or_init_instance::<f64, _>(rt, this, |st| *st = v);
    Ok(JniRet::Void)
}

fn fallback_double_value_of(
    rt: &JniRuntime,
    _this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let v = args.first().map(|a| a.as_double()).unwrap_or(0.0);
    Ok(JniRet::Object(rt.new_instance("java/lang/Double", v)))
}

fn fallback_double_double_value(
    rt: &JniRuntime,
    this: JHandle,
    _args: &[JniArg],
) -> JniResult<JniRet> {
    let v = rt.with_instance::<f64, _>(this, |st| *st).unwrap_or(0.0);
    Ok(JniRet::Double(v))
}

fn fallback_double_parse_double(
    rt: &JniRuntime,
    _this: JHandle,
    args: &[JniArg],
) -> JniResult<JniRet> {
    let s = args
        .first()
        .and_then(|a| rt.get_string(a.as_handle()))
        .unwrap_or_default();
    let v = s.trim().parse::<f64>().unwrap_or(0.0);
    Ok(JniRet::Double(v))
}

// ---------------------------------------------------------------------------
// Registration
// ---------------------------------------------------------------------------

pub fn register_classes(reg: &mut ClassRegistry) {
    reg.register(
        ClassBuilder::new("android/media/MediaCodec")
            .static_field(
                "INFO_TRY_AGAIN_LATER",
                "I",
                |_, _| Ok(JniRet::Int(INFO_TRY_AGAIN_LATER)),
                None,
            )
            .static_field(
                "INFO_OUTPUT_FORMAT_CHANGED",
                "I",
                |_, _| Ok(JniRet::Int(INFO_OUTPUT_FORMAT_CHANGED)),
                None,
            )
            .static_field(
                "INFO_OUTPUT_BUFFERS_CHANGED",
                "I",
                |_, _| Ok(JniRet::Int(INFO_OUTPUT_BUFFERS_CHANGED)),
                None,
            )
            .static_field(
                "BUFFER_FLAG_CODEC_CONFIG",
                "I",
                |_, _| Ok(JniRet::Int(BUFFER_FLAG_CODEC_CONFIG)),
                None,
            )
            .static_field(
                "BUFFER_FLAG_END_OF_STREAM",
                "I",
                |_, _| Ok(JniRet::Int(BUFFER_FLAG_END_OF_STREAM)),
                None,
            )
            .static_method(
                "createDecoderByType",
                "(Ljava/lang/String;)Landroid/media/MediaCodec;",
                mc_create_decoder_by_type,
            )
            .method(
                "configure",
                "(Landroid/media/MediaFormat;Landroid/view/Surface;Landroid/media/MediaCrypto;I)V",
                mc_configure,
            )
            .method("getName", "()Ljava/lang/String;", mc_get_name)
            .method("start", "()V", mc_start)
            .method("stop", "()V", mc_stop)
            .method("flush", "()V", mc_flush)
            .method("release", "()V", mc_release)
            .method("dequeueInputBuffer", "(J)I", mc_dequeue_input_buffer)
            .method(
                "getInputBuffer",
                "(I)Ljava/nio/ByteBuffer;",
                mc_get_input_buffer,
            )
            .method("queueInputBuffer", "(IIIJI)V", mc_queue_input_buffer)
            .method(
                "dequeueOutputBuffer",
                "(Landroid/media/MediaCodec$BufferInfo;J)I",
                mc_dequeue_output_buffer,
            )
            .method(
                "getOutputImage",
                "(I)Landroid/media/Image;",
                mc_get_output_image,
            )
            .method("releaseOutputBuffer", "(IZ)V", mc_release_output_buffer)
            .method(
                "getOutputFormat",
                "()Landroid/media/MediaFormat;",
                mc_get_output_format,
            )
            .method(
                "getCodecInfo",
                "()Landroid/media/MediaCodecInfo;",
                mc_get_codec_info,
            )
            .build(),
    );

    reg.register(
        ClassBuilder::new("android/media/MediaFormat")
            .static_method(
                "createVideoFormat",
                "(Ljava/lang/String;II)Landroid/media/MediaFormat;",
                mf_create_video_format,
            )
            .method("getInteger", "(Ljava/lang/String;)I", mf_get_integer)
            .method("setInteger", "(Ljava/lang/String;I)V", mf_set_integer)
            .method("containsKey", "(Ljava/lang/String;)Z", mf_contains_key)
            .method(
                "getString",
                "(Ljava/lang/String;)Ljava/lang/String;",
                mf_get_string,
            )
            .method(
                "setString",
                "(Ljava/lang/String;Ljava/lang/String;)V",
                mf_set_string,
            )
            .build(),
    );

    reg.register(
        ClassBuilder::new("android/media/MediaCodec$BufferInfo")
            .method("<init>", "()V", bi_init)
            .field("size", "I", bi_get_size, Some(bi_set_size))
            .field("offset", "I", bi_get_offset, Some(bi_set_offset))
            .field("presentationTimeUs", "J", bi_get_pts, Some(bi_set_pts))
            .field("flags", "I", bi_get_flags, Some(bi_set_flags))
            .build(),
    );

    reg.register(
        ClassBuilder::new("android/media/MediaCodecInfo")
            .method(
                "getCapabilitiesForType",
                "(Ljava/lang/String;)Landroid/media/MediaCodecInfo$CodecCapabilities;",
                mci_get_capabilities_for_type,
            )
            .method("getName", "()Ljava/lang/String;", mci_get_name)
            .build(),
    );

    reg.register(
        ClassBuilder::new("android/media/MediaCodecInfo$CodecCapabilities")
            .method(
                "getVideoCapabilities",
                "()Landroid/media/MediaCodecInfo$VideoCapabilities;",
                cc_get_video_capabilities,
            )
            .build(),
    );

    reg.register(
        ClassBuilder::new("android/media/MediaCodecInfo$VideoCapabilities")
            .method(
                "getSupportedWidths",
                "()Landroid/util/Range;",
                vc_get_supported_widths,
            )
            .method(
                "getSupportedHeights",
                "()Landroid/util/Range;",
                vc_get_supported_heights,
            )
            .method(
                "getSupportedFrameRatesFor",
                "(II)Landroid/util/Range;",
                vc_get_supported_frame_rates_for,
            )
            .method("isSizeSupported", "(II)Z", vc_is_size_supported)
            .method(
                "areSizeAndRateSupported",
                "(IID)Z",
                vc_are_size_and_rate_supported,
            )
            .build(),
    );

    reg.register(
        ClassBuilder::new("android/util/Range")
            .method("getLower", "()Ljava/lang/Comparable;", range_get_lower)
            .method("getUpper", "()Ljava/lang/Comparable;", range_get_upper)
            .build(),
    );

    reg.register(
        ClassBuilder::new("android/media/MediaCodec$CodecException")
            .super_class("java/lang/IllegalStateException")
            .method("isRecoverable", "()Z", ce_is_recoverable)
            .method("isTransient", "()Z", ce_is_transient)
            .method(
                "getDiagnosticInfo",
                "()Ljava/lang/String;",
                ce_get_diagnostic_info,
            )
            .build(),
    );

    reg.register(
        ClassBuilder::new("android/media/Image")
            .method("getPlanes", "()[Landroid/media/Image$Plane;", img_get_planes)
            .method("getWidth", "()I", img_get_width)
            .method("getHeight", "()I", img_get_height)
            .method("getFormat", "()I", img_get_format)
            .method("getTimestamp", "()J", img_get_timestamp)
            .method("close", "()V", img_close)
            .build(),
    );

    reg.register(
        ClassBuilder::new("android/media/Image$Plane")
            .method("getBuffer", "()Ljava/nio/ByteBuffer;", plane_get_buffer)
            .method("getRowStride", "()I", plane_get_row_stride)
            .method("getPixelStride", "()I", plane_get_pixel_stride)
            .build(),
    );

    if reg.get_class("java/lang/Integer").is_none() {
        reg.register(
            ClassBuilder::new("java/lang/Integer")
                .method("<init>", "(I)V", fallback_integer_init)
                .static_method("valueOf", "(I)Ljava/lang/Integer;", fallback_integer_value_of)
                .static_method("parseInt", "(Ljava/lang/String;)I", fallback_integer_parse_int)
                .method("intValue", "()I", fallback_integer_int_value)
                .build(),
        );
    }

    if reg.get_class("java/lang/Double").is_none() {
        reg.register(
            ClassBuilder::new("java/lang/Double")
                .method("<init>", "(D)V", fallback_double_init)
                .static_method("valueOf", "(D)Ljava/lang/Double;", fallback_double_value_of)
                .static_method(
                    "parseDouble",
                    "(Ljava/lang/String;)D",
                    fallback_double_parse_double,
                )
                .method("doubleValue", "()D", fallback_double_double_value)
                .build(),
        );
    }
}

// ---------------------------------------------------------------------------
// Unit tests
// ---------------------------------------------------------------------------

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::c_char;
    use std::sync::atomic::{AtomicBool, AtomicI32, AtomicUsize, Ordering};

    static MOCK_CREATED: AtomicBool = AtomicBool::new(false);
    static MOCK_CONFIG_W: AtomicI32 = AtomicI32::new(0);
    static MOCK_CONFIG_H: AtomicI32 = AtomicI32::new(0);
    static MOCK_QUEUED_LEN: AtomicUsize = AtomicUsize::new(0);
    static MOCK_RELEASED_FRAME: AtomicI32 = AtomicI32::new(-1);
    static MOCK_DESTROYED: AtomicBool = AtomicBool::new(false);
    static mut MOCK_Y_PLANE: [u8; 16] = [0x11; 16];
    static mut MOCK_U_PLANE: [u8; 4] = [0x22; 4];
    static mut MOCK_V_PLANE: [u8; 4] = [0x33; 4];

    extern "C" fn mock_mc_create(_mime: *const c_char) -> *mut c_void {
        MOCK_CREATED.store(true, Ordering::SeqCst);
        0x1234usize as *mut c_void
    }

    extern "C" fn mock_mc_configure(_dec: *mut c_void, w: i32, h: i32) -> i32 {
        MOCK_CONFIG_W.store(w, Ordering::SeqCst);
        MOCK_CONFIG_H.store(h, Ordering::SeqCst);
        0
    }

    extern "C" fn mock_mc_queue_input(
        _dec: *mut c_void,
        _data: *const u8,
        len: usize,
        _pts: i64,
        _flags: i32,
    ) -> i32 {
        MOCK_QUEUED_LEN.store(len, Ordering::SeqCst);
        0
    }

    extern "C" fn mock_mc_dequeue_output(
        _dec: *mut c_void,
        out_planes: *mut *mut u8,
        out_strides: *mut i32,
        out_sizes: *mut i32,
        out_w: *mut i32,
        out_h: *mut i32,
        out_pts: *mut i64,
    ) -> i32 {
        unsafe {
            *out_planes.add(0) = std::ptr::addr_of_mut!(MOCK_Y_PLANE) as *mut u8;
            *out_planes.add(1) = std::ptr::addr_of_mut!(MOCK_U_PLANE) as *mut u8;
            *out_planes.add(2) = std::ptr::addr_of_mut!(MOCK_V_PLANE) as *mut u8;
            *out_strides.add(0) = 4;
            *out_strides.add(1) = 2;
            *out_strides.add(2) = 2;
            *out_sizes.add(0) = 16;
            *out_sizes.add(1) = 4;
            *out_sizes.add(2) = 4;
            *out_w = 4;
            *out_h = 4;
            *out_pts = 33_333;
        }
        7
    }

    extern "C" fn mock_mc_release_frame(_dec: *mut c_void, idx: i32) {
        MOCK_RELEASED_FRAME.store(idx, Ordering::SeqCst);
    }

    extern "C" fn mock_mc_destroy(_dec: *mut c_void) {
        MOCK_DESTROYED.store(true, Ordering::SeqCst);
    }

    #[test]
    fn test_media_classes_registered() {
        let mut reg = ClassRegistry::new();
        register_classes(&mut reg);
        for cls in [
            "android/media/MediaCodec",
            "android/media/MediaFormat",
            "android/media/MediaCodec$BufferInfo",
            "android/media/MediaCodecInfo",
            "android/media/MediaCodecInfo$CodecCapabilities",
            "android/media/MediaCodecInfo$VideoCapabilities",
            "android/util/Range",
            "android/media/MediaCodec$CodecException",
            "android/media/Image",
            "android/media/Image$Plane",
        ] {
            assert!(reg.get_class(cls).is_some(), "missing class {cls}");
        }
    }

    #[test]
    fn test_media_format_get_set_integer() {
        let rt = JniRuntime::new(RuntimeConfig::default(), JniFakeCallbacks::default());
        let mime = rt.new_string("video/avc");
        if mime == NULL_HANDLE {
            // ObjectTable not yet wired (stubbed); verify pure state directly.
            let mut st = MediaFormatState::new_video("video/avc".to_string(), 1920, 1080);
            assert_eq!(st.get_integer("width"), 1920);
            assert_eq!(st.get_integer("height"), 1080);
            assert_eq!(st.get_integer("color-format"), COLOR_FORMAT_YUV420_FLEXIBLE);
            assert_eq!(st.get_integer("crop-right"), 1919);
            assert_eq!(st.get_integer("crop-bottom"), 1079);
            st.ints.insert("frame-rate".to_string(), 60);
            assert_eq!(st.get_integer("frame-rate"), 60);
            return;
        }

        let fmt = mf_create_video_format(
            &rt,
            NULL_HANDLE,
            &[JniArg::Object(mime), JniArg::Int(1920), JniArg::Int(1080)],
        )
        .unwrap()
        .into_handle();

        let k_w = rt.new_string("width");
        let k_cf = rt.new_string("color-format");
        let k_cr = rt.new_string("crop-right");
        let k_fps = rt.new_string("frame-rate");

        assert_eq!(
            mf_get_integer(&rt, fmt, &[JniArg::Object(k_w)])
                .unwrap()
                .into_int(),
            1920
        );
        assert_eq!(
            mf_get_integer(&rt, fmt, &[JniArg::Object(k_cf)])
                .unwrap()
                .into_int(),
            COLOR_FORMAT_YUV420_FLEXIBLE
        );
        assert_eq!(
            mf_get_integer(&rt, fmt, &[JniArg::Object(k_cr)])
                .unwrap()
                .into_int(),
            1919
        );

        mf_set_integer(&rt, fmt, &[JniArg::Object(k_fps), JniArg::Int(60)]).unwrap();
        assert_eq!(
            mf_get_integer(&rt, fmt, &[JniArg::Object(k_fps)])
                .unwrap()
                .into_int(),
            60
        );
    }

    #[test]
    fn test_buffer_info_roundtrip() {
        let rt = JniRuntime::new(RuntimeConfig::default(), JniFakeCallbacks::default());
        let bi = rt.new_empty_instance("android/media/MediaCodec$BufferInfo");
        if bi == NULL_HANDLE {
            return;
        }
        bi_init(&rt, bi, &[]).unwrap();
        bi_set_size(&rt, bi, JniArg::Int(4096)).unwrap();
        bi_set_offset(&rt, bi, JniArg::Int(16)).unwrap();
        bi_set_pts(&rt, bi, JniArg::Long(123_456)).unwrap();
        assert_eq!(bi_get_size(&rt, bi).unwrap().into_int(), 4096);
        assert_eq!(bi_get_offset(&rt, bi).unwrap().into_int(), 16);
        assert_eq!(bi_get_pts(&rt, bi).unwrap().into_long(), 123_456);
    }

    #[test]
    fn test_mediacodec_lifecycle_with_mock_callbacks() {
        MOCK_CREATED.store(false, Ordering::SeqCst);
        MOCK_CONFIG_W.store(0, Ordering::SeqCst);
        MOCK_CONFIG_H.store(0, Ordering::SeqCst);
        MOCK_QUEUED_LEN.store(0, Ordering::SeqCst);
        MOCK_RELEASED_FRAME.store(-1, Ordering::SeqCst);
        MOCK_DESTROYED.store(false, Ordering::SeqCst);

        let cbs = JniFakeCallbacks {
            mc_create: Some(mock_mc_create),
            mc_configure: Some(mock_mc_configure),
            mc_queue_input: Some(mock_mc_queue_input),
            mc_dequeue_output: Some(mock_mc_dequeue_output),
            mc_release_frame: Some(mock_mc_release_frame),
            mc_destroy: Some(mock_mc_destroy),
            ..JniFakeCallbacks::default()
        };
        let rt = JniRuntime::new(RuntimeConfig::default(), cbs);
        let mime = rt.new_string("video/avc");
        if mime == NULL_HANDLE {
            return;
        }

        let codec = mc_create_decoder_by_type(&rt, NULL_HANDLE, &[JniArg::Object(mime)])
            .unwrap()
            .into_handle();
        assert!(MOCK_CREATED.load(Ordering::SeqCst));

        let fmt = mf_create_video_format(
            &rt,
            NULL_HANDLE,
            &[JniArg::Object(mime), JniArg::Int(1280), JniArg::Int(720)],
        )
        .unwrap()
        .into_handle();
        mc_configure(
            &rt,
            codec,
            &[
                JniArg::Object(fmt),
                JniArg::Object(NULL_HANDLE),
                JniArg::Object(NULL_HANDLE),
                JniArg::Int(0),
            ],
        )
        .unwrap();
        assert_eq!(MOCK_CONFIG_W.load(Ordering::SeqCst), 1280);
        assert_eq!(MOCK_CONFIG_H.load(Ordering::SeqCst), 720);

        mc_start(&rt, codec, &[]).unwrap();

        let in_idx = mc_dequeue_input_buffer(&rt, codec, &[JniArg::Long(0)])
            .unwrap()
            .into_int();
        assert_eq!(in_idx, 0);
        let in_buf = mc_get_input_buffer(&rt, codec, &[JniArg::Int(in_idx)])
            .unwrap()
            .into_handle();
        assert_ne!(in_buf, NULL_HANDLE);

        mc_queue_input_buffer(
            &rt,
            codec,
            &[
                JniArg::Int(in_idx),
                JniArg::Int(0),
                JniArg::Int(512),
                JniArg::Long(10_000),
                JniArg::Int(0),
            ],
        )
        .unwrap();
        assert_eq!(MOCK_QUEUED_LEN.load(Ordering::SeqCst), 512);

        let bi = rt.new_empty_instance("android/media/MediaCodec$BufferInfo");
        bi_init(&rt, bi, &[]).unwrap();

        // First dequeue emits INFO_OUTPUT_FORMAT_CHANGED (-2)
        let out1 = mc_dequeue_output_buffer(&rt, codec, &[JniArg::Object(bi), JniArg::Long(0)])
            .unwrap()
            .into_int();
        assert_eq!(out1, INFO_OUTPUT_FORMAT_CHANGED);

        // Second dequeue returns frame index 7 and populates BufferInfo
        let out2 = mc_dequeue_output_buffer(&rt, codec, &[JniArg::Object(bi), JniArg::Long(0)])
            .unwrap()
            .into_int();
        assert_eq!(out2, 7);
        assert_eq!(bi_get_size(&rt, bi).unwrap().into_int(), 24);
        assert_eq!(bi_get_pts(&rt, bi).unwrap().into_long(), 33_333);

        let img = mc_get_output_image(&rt, codec, &[JniArg::Int(7)])
            .unwrap()
            .into_handle();
        assert_ne!(img, NULL_HANDLE);
        let planes_arr = img_get_planes(&rt, img, &[]).unwrap().into_handle();
        assert_ne!(planes_arr, NULL_HANDLE);

        mc_release_output_buffer(&rt, codec, &[JniArg::Int(7), JniArg::Bool(false)]).unwrap();
        assert_eq!(MOCK_RELEASED_FRAME.load(Ordering::SeqCst), 7);

        mc_stop(&rt, codec, &[]).unwrap();
        mc_release(&rt, codec, &[]).unwrap();
        assert!(MOCK_DESTROYED.load(Ordering::SeqCst));
    }
}
