#ifndef JNI_FAKE_H
#define JNI_FAKE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Standard JNI primitive types */
typedef uint8_t  jf_boolean;
typedef int8_t   jf_byte;
typedef uint16_t jf_char;
typedef int16_t  jf_short;
typedef int32_t  jf_int;
typedef int64_t  jf_long;
typedef float    jf_float;
typedef double   jf_double;
typedef int32_t  jf_size;

typedef void*    jf_object;
typedef void*    jf_class;
typedef void*    jf_string;
typedef void*    jf_array;
typedef void*    jf_throwable;
typedef const void* jf_method_id;
typedef const void* jf_field_id;

typedef union jf_value {
    jf_boolean z;
    jf_byte    b;
    jf_char    c;
    jf_short   s;
    jf_int     i;
    jf_long    j;
    jf_float   f;
    jf_double  d;
    jf_object  l;
} jf_value;

typedef struct jf_native_method {
    const char* name;
    const char* signature;
    void*       fn_ptr;
} jf_native_method;

/* Host configuration passed from ScarletNX */
typedef struct JniFakeConfig {
    const char* package_name;
    const char* data_dir;
    const char* cache_dir;
    const char* external_files_dir;
    const char* apk_path;
    const char* webview_socket_path;
    int32_t     display_width;
    int32_t     display_height;
    int32_t     display_dpi;
    float       refresh_rate;
} JniFakeConfig;

/* Optional host callbacks provided by ScarletNX native core */
typedef struct JniFakeCallbacks {
    bool (*load_library)(const char* name);
    int32_t (*invoke_guest_native)(
        void* fn_ptr,
        void* env,
        void* this_or_class,
        const char* signature,
        const jf_value* args,
        int32_t argc,
        jf_value* ret_out
    );
    void (*soft_input_show)(const char* initial_text, int32_t input_type, bool multiline);
    void (*soft_input_hide)(void);
    void (*log_message)(int32_t level, const char* tag, const char* msg);
    /* Optional FFmpeg MediaCodec bridge hooks (NULL -> software stub) */
    void* (*mc_create)(const char* mime);
    int32_t (*mc_configure)(void* decoder, int32_t width, int32_t height);
    int32_t (*mc_queue_input)(void* decoder, const uint8_t* data, size_t len, int64_t pts_us, int32_t flags);
    int32_t (*mc_dequeue_output)(
        void* decoder,
        uint8_t** out_planes,
        int32_t* out_strides,
        int32_t* out_sizes,
        int32_t* out_width,
        int32_t* out_height,
        int64_t* out_pts_us
    );
    void (*mc_release_frame)(void* decoder, int32_t frame_index);
    void (*mc_destroy)(void* decoder);
    /* Optional APK asset reader (returns malloc'd buffer freed via free_asset) */
    uint8_t* (*read_asset)(const char* asset_path, size_t* out_size);
    void (*free_asset)(uint8_t* ptr);
} JniFakeCallbacks;

/* Lifecycle */
int32_t jni_fake_init(const JniFakeConfig* cfg, const JniFakeCallbacks* cbs);
void    jni_fake_shutdown(void);

/* Obtain standard JavaVM* and JNIEnv* pointers (binary-compatible with jni.h) */
void*   jni_fake_get_vm(void);
void*   jni_fake_get_env(void);

/* Look up a guest native method registered via RegisterNatives (NULL if not registered) */
void*   jni_fake_lookup_native(const char* class_name, const char* method_name, const char* signature);

/* Copy the JNI method signature string for a jmethodID into buf (NUL-terminated). Returns length written. */
size_t  jni_fake_method_signature(jf_method_id mid, char* buf, size_t buf_len);

/* Update dynamic display metrics (e.g. window resize / monitor switch) */
void    jni_fake_update_display(int32_t width, int32_t height, int32_t dpi, float refresh_rate);

/* Unity 6 host-side event helpers */
void    jni_fake_unity_on_surface(void* native_window_ptr);
bool    jni_fake_unity_render_frame(void);
bool    jni_fake_unity_inject_touch(int32_t action, int32_t pointer_id, float x, float y, int64_t event_time_ms);
bool    jni_fake_unity_inject_key(int32_t action, int32_t key_code, int32_t meta_state);
void    jni_fake_unity_set_input_text(const char* text, bool closed);
void    jni_fake_unity_send_message(const char* game_object, const char* method, const char* message);

/* The WebView the game shows now (for a host with no browser of its own): its URL, NUL-terminated and cut to
   url_cap bytes, and its area {x, y, width, height} in display pixels. False when none is on screen. */
bool    jni_fake_webview_shown(char* url, size_t url_cap, int32_t rect[4]);

#ifdef __cplusplus
}
#endif

#endif /* JNI_FAKE_H */
