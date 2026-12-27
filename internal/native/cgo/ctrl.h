#ifndef VIDEO_DAEMON_CTRL_H
#define VIDEO_DAEMON_CTRL_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct
{
    bool ready;
    uint8_t streaming;
    const char *error;
    u_int16_t width;
    u_int16_t height;
    double frame_per_second;
} jetkvm_video_state_t;

// Runtime encoder tunables (see video_set_encoder_params in video.c).
typedef struct
{
    int min_qp;           // 8-40
    int max_qp;           // min_qp-51
    double gop_seconds;   // 0.5-300
    bool aq;              // keep Rockchip texture-adaptive QP
    int max_fps;          // 1-120, 0 = source fps
    int bitrate_kbps;     // 100-50000, 0 = derived from the quality factor
    int max_bitrate_kbps; // 100-50000 (>= bitrate_kbps), 0 = 1.5x target
    int still_qp;         // 1-51: QP of the keyframe that refreshes a still screen (>= min_qp: off)
    bool auto_refresh;    // the still refresh starts on its own (else only on request)
    int pace_kbps;        // 0 = off, else 100-50000: captured frames are left out while encoded bytes run ahead of it (D18)
} jetkvm_venc_params_t;

// A region to refresh, in frame pixels (video_refresh_regions).
typedef struct
{
    int x;
    int y;
    int w;
    int h;
} jetkvm_rect_t;

// video_refresh_regions results other than 0.
#define JETKVM_REFRESH_INVALID (-1) // rect count, qp or frames out of range
#define JETKVM_REFRESH_NOT_STREAMING (-2)
#define JETKVM_REFRESH_OUTSIDE (-3) // a rect lies outside the frame

typedef struct
{
    jetkvm_venc_params_t params;
    int source_fps;
    int encode_fps;
    int gop_frames;
    int effective_bitrate_kbps;
    int effective_max_bitrate_kbps;
    int codec; // 0 = H.264, 1 = H.265
    bool streaming;
} jetkvm_venc_status_t;

typedef void (jetkvm_video_state_handler_t)(jetkvm_video_state_t *state);
typedef void (jetkvm_log_handler_t)(int level, const char *filename, const char *funcname, int line, const char *message);
typedef void (jetkvm_rpc_handler_t)(const char *method, const char *params);
typedef void (jetkvm_video_handler_t)(const uint8_t *frame, ssize_t len, uint64_t pts_us, int codec);
typedef void (jetkvm_jpeg_handler_t)(const uint8_t *frame, ssize_t len, uint64_t pts_us);
typedef void (jetkvm_indev_handler_t)(int code);

void jetkvm_set_log_handler(jetkvm_log_handler_t *handler);
void jetkvm_set_video_handler(jetkvm_video_handler_t *handler);
void jetkvm_set_jpeg_handler(jetkvm_jpeg_handler_t *handler);
void jetkvm_set_indev_handler(jetkvm_indev_handler_t *handler);
void jetkvm_set_rpc_handler(jetkvm_rpc_handler_t *handler);
void jetkvm_call_rpc_handler(const char *method, const char *params);
void jetkvm_set_video_state_handler(jetkvm_video_state_handler_t *handler);
void jetkvm_crash();

void jetkvm_ui_set_var(const char *name, const char *value);
const char *jetkvm_ui_get_var(const char *name);

void jetkvm_ui_init(u_int16_t rotation);
uint32_t jetkvm_ui_tick();


void jetkvm_ui_set_rotation(u_int16_t rotation);
const char *jetkvm_ui_get_current_screen();
void jetkvm_ui_load_screen(const char *obj_name);
int jetkvm_ui_set_text(const char *obj_name, const char *text);
void jetkvm_ui_set_image(const char *obj_name, const char *image_name);
void jetkvm_ui_add_state(const char *obj_name, const char *state_name);
void jetkvm_ui_clear_state(const char *obj_name, const char *state_name);
void jetkvm_ui_fade_in(const char *obj_name, u_int32_t duration);
void jetkvm_ui_fade_out(const char *obj_name, u_int32_t duration);
void jetkvm_ui_set_opacity(const char *obj_name, u_int8_t opacity);
int jetkvm_ui_add_flag(const char *obj_name, const char *flag_name);
int jetkvm_ui_clear_flag(const char *obj_name, const char *flag_name);

const char *jetkvm_ui_get_lvgl_version();

const char *jetkvm_ui_event_code_to_name(int code);

int jetkvm_video_init(float quality_factor);
void jetkvm_video_shutdown();
void jetkvm_video_start();
void jetkvm_video_stop();
uint8_t jetkvm_video_get_streaming_status();
int jetkvm_video_request_keyframe();
int jetkvm_video_set_encoder_params(const jetkvm_venc_params_t *params);
int jetkvm_video_refresh_regions(const jetkvm_rect_t *rects, int count, int qp, int frames);
// A picture of the screen (D20): the next captured frame as YUYV, scaled to
// fit max_w x max_h, into out (cap bytes). 0, or -3 when no frame came
// within timeout_ms (not streaming, no signal), -2 when another grab waits.
int jetkvm_video_grab_frame(uint8_t *out, int cap, int max_w, int max_h, int timeout_ms, int *w, int *h);
void jetkvm_video_get_encoder_status(jetkvm_venc_status_t *status);
void jetkvm_video_reset_encoder_params(void);
int jetkvm_video_set_quality_factor(float quality_factor);
float jetkvm_video_get_quality_factor();
int jetkvm_video_set_codec_type(int codec_type);
int jetkvm_video_get_codec_type();
int jetkvm_video_set_edid(const char *edid_hex);
char *jetkvm_video_get_edid_hex();
char *jetkvm_video_log_status();
#define JETKVM_VIDEO_SNAPSHOT_OK 0
#define JETKVM_VIDEO_SNAPSHOT_NO_FRAME -1
#define JETKVM_VIDEO_SNAPSHOT_BAD_REGION -2
#define JETKVM_VIDEO_SNAPSHOT_FAILED -3

#define JETKVM_VIDEO_SNAPSHOT_MAX_WIDTH 1280
#define JETKVM_VIDEO_SNAPSHOT_MAX_HEIGHT 720
#define JETKVM_VIDEO_SNAPSHOT_MAX_BYTES (JETKVM_VIDEO_SNAPSHOT_MAX_WIDTH * JETKVM_VIDEO_SNAPSHOT_MAX_HEIGHT)

typedef struct
{
    uint32_t crop_x, crop_y, crop_width, crop_height;
    bool fingerprint_only;
    int timeout_ms;
    uint8_t *out;
} jetkvm_video_snapshot_request_t;

typedef struct
{
    uint32_t len;
    uint32_t source_width, source_height;
    uint32_t width, height;
    uint64_t fingerprint;
} jetkvm_video_snapshot_result_t;

int jetkvm_video_snapshot(const jetkvm_video_snapshot_request_t *request, jetkvm_video_snapshot_result_t *result);

#define JETKVM_VIDEO_JPEG_MAX_BYTES (1920 * 1080)

void jetkvm_video_set_jpeg_stream(bool enabled, uint32_t fps, uint32_t quality);
int jetkvm_video_set_transport(int sock_fd, int ring_fd);
jetkvm_video_state_t *jetkvm_video_get_status();

void video_report_format(bool ready, const char *error, u_int16_t width, u_int16_t height, double frame_per_second);
void video_send_format_report();
int video_send_frame(const uint8_t *frame, ssize_t len, uint64_t pts_us, int codec);
int video_send_jpeg(const uint8_t *frame, ssize_t len, uint64_t pts_us);
int video_set_encoder_params(const jetkvm_venc_params_t *params);
int video_refresh_regions(const jetkvm_rect_t *rects, int count, int qp, int frames);
int video_grab_frame(uint8_t *out, int cap, int max_w, int max_h, int timeout_ms, int *w, int *h);
void video_get_encoder_status(jetkvm_venc_status_t *status);
void video_reset_encoder_params(void);



#endif //VIDEO_DAEMON_CTRL_H
