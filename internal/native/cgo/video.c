#define _POSIX_C_SOURCE 200809L
#include <unistd.h>
#include <time.h>
#include <rk_type.h>
#include <rk_mpi_venc.h>
#include <rk_mpi_sys.h>
#include <string.h>
#include <stdlib.h>
#include <rk_debug.h>
#include <malloc.h>
#include <stdbool.h>
#include <rk_mpi_mb.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <errno.h>
#include <unistd.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <rk_mpi_mmz.h>
#include <pthread.h>
#include <sched.h>
#include <sys/eventfd.h>
#include <poll.h>
#include <stdlib.h>
#include <assert.h>
#include <sys/un.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <linux/dma-buf.h>
#include "video.h"
#include "video_ring.h"
#include "ctrl.h"
#include "log.h"

#define VIDEO_DEV "/dev/video0"
#define SUB_DEV "/dev/v4l-subdev2"
#define SLEEP_MODE_FILE "/sys/devices/platform/ff470000.i2c/i2c-4/4-000f/sleep_mode"

#define SIGNAL_LOCK_TIMEOUT_US 1000000
#define STALL_US 100000
#define STALL_POLL_MS 20
#define NEW_MODE_STABLE_MS 80

#define RK_ALIGN(x, a) (((x) + (a)-1) & ~((a)-1))
#define RK_ALIGN_2(x) RK_ALIGN(x, 2)
#define RK_ALIGN_16(x) RK_ALIGN(x, 16)
#define RK_ALIGN_32(x) RK_ALIGN(x, 32)

// The capture driver lays rows out at its own stride, which is the frame
// width rather than a 16-pixel multiple; the encoder has to read rows at
// that stride or a width such as 1080 shears into diagonal bands. The
// encoder takes a stride only when it is a multiple of 16 bytes (8 YUYV
// pixels); for a width such as 1366 it keeps the aligned value it always
// used, and that width shears as before instead of producing nothing.
static uint32_t capture_stride_px = 0;

static uint32_t venc_vir_width(uint32_t width)
{
    if (capture_stride_px >= width && capture_stride_px % 8 == 0)
        return capture_stride_px;
    return RK_ALIGN_16(width);
}

int sub_dev_fd = -1;
static int stop_event_fd = -1;
static int stall_event_fd = -1;
#define VENC_CHANNEL 0
MB_POOL memPool = MB_INVALID_POOLID;

bool sleep_mode_available = false;
bool should_exit = false;
float quality_factor = 1.0f;
int codec_type = 0;
static atomic_int venc_codec_type = 0;
static atomic_uint venc_width = 0;
static atomic_uint venc_height = 0;

static void *venc_read_stream(void *arg);

RK_U64 get_us()
{
    struct timespec time = {0, 0};
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (RK_U64)time.tv_sec * 1000000 + (RK_U64)time.tv_nsec / 1000; /* microseconds */
}

// ---- per-frame timing (JETKVM_TIMING=1, D11): logged every 2 s ----
static uint32_t early_eI, early_eP, early_off; // capture thread only
uint32_t detected_line_ns = 0;
#define TM_N 512
typedef struct { uint32_t v[TM_N]; int n; } tm_series_t;
static int tm_enabled = -1;
static pthread_mutex_t tm_mutex = PTHREAD_MUTEX_INITIALIZER;
static tm_series_t tm_cap, tm_send, tm_enc, tm_hand, tm_size;
static RK_U64 tm_last_report;

static bool tm_on(void)
{
    if (tm_enabled < 0)
    {
        const char *s = getenv("JETKVM_TIMING");
        tm_enabled = s != NULL && s[0] == '1';
    }
    return tm_enabled == 1;
}

static void tm_add(tm_series_t *t, uint32_t v)
{
    if (t->n < TM_N)
        t->v[t->n++] = v;
}

static int tm_cmp(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static void tm_stat(tm_series_t *t, uint32_t *p50, uint32_t *p90, uint32_t *mx)
{
    *p50 = *p90 = *mx = 0;
    if (t->n == 0)
        return;
    qsort(t->v, t->n, sizeof(uint32_t), tm_cmp);
    *p50 = t->v[t->n / 2];
    *p90 = t->v[(t->n * 9) / 10];
    *mx = t->v[t->n - 1];
}

static void tm_maybe_report(void)
{
    RK_U64 now = get_us();
    if (tm_last_report == 0)
        tm_last_report = now;
    if (now - tm_last_report < 2000000)
        return;
    tm_last_report = now;
    uint32_t c50, c90, cmx, s50, s90, smx, e50, e90, emx, h50, h90, hmx, z50, z90, zmx;
    int n = tm_enc.n;
    tm_stat(&tm_cap, &c50, &c90, &cmx);
    tm_stat(&tm_send, &s50, &s90, &smx);
    tm_stat(&tm_enc, &e50, &e90, &emx);
    tm_stat(&tm_hand, &h50, &h90, &hmx);
    tm_stat(&tm_size, &z50, &z90, &zmx);
    log_notice("TIMING n=%d cap_us %u/%u/%u send_us %u/%u/%u f2o_us %u/%u/%u hand_us %u/%u/%u size %u/%u/%u eI %u eP %u off %u line_ns %u",
               n, c50, c90, cmx, s50, s90, smx, e50, e90, emx, h50, h90, hmx, z50, z90, zmx, early_eI, early_eP, early_off, detected_line_ns);
    tm_cap.n = tm_send.n = tm_enc.n = tm_hand.n = tm_size.n = 0;
}
// ---- end per-frame timing ----


static bool ensure_sleep_mode_disabled()
{
    if (!sleep_mode_available)
        return false;

    int fd = open(SLEEP_MODE_FILE, O_RDWR);
    if (fd < 0)
    {
        log_error("Failed to open sleep mode file: %s", strerror(errno));
        return false;
    }
    char mode = '0';
    bool asleep = read(fd, &mode, 1) == 1 && mode != '0';
    if (asleep)
    {
        log_info("waking the capture chip");
        lseek(fd, 0, SEEK_SET);
        if (write(fd, "0", 1) != 1)
            log_error("Failed to wake the capture chip: %s", strerror(errno));
    }
    close(fd);
    return asleep;
}

static void detect_sleep_mode()
{
    if (access(SLEEP_MODE_FILE, F_OK) != 0) {
        sleep_mode_available = false;
        return;
    }
    sleep_mode_available = true;
    ensure_sleep_mode_disabled();
}

double calculate_bitrate(float bitrate_factor, int width, int height)
{
    const int32_t base_bitrate_high = 4000;
    const int32_t base_bitrate_low = 512;

    double pixels = (double)width * height;
    double ref_pixels = 1920.0 * 1080.0;

    double scale_factor = pixels / ref_pixels;

    int32_t base_bitrate = base_bitrate_low + (int32_t)((base_bitrate_high - base_bitrate_low) * bitrate_factor);

    int32_t bitrate = (int32_t)(base_bitrate * scale_factor);

    const int32_t min_bitrate = 200;
    if (bitrate < min_bitrate)
    {
        bitrate = min_bitrate;
    }

    return bitrate;
}

// The TC358749 bridge always converts to BT.601 limited-range YCbCr for the
// YUV 4:2:2 bus format (tc35874x.c tc35874x_set_csi_color_space():
// MASK_VOUT_COLOR_601_YCBCR_LIMITED), whatever the resolution. Measured
// against a test image: decoded colors match the BT.601 matrix within 0.5
// code values, the BT.709 matrix is off by ~8. The content is an sRGB desktop,
// so only the matrix is 601: tag BT.709 (~sRGB) primaries/transfer with the
// BT.601 matrix, limited range. Tagging only; the conversion is the bridge's.
static void set_v4l2_yuv_colorimetry(struct v4l2_pix_format_mplane *pix)
{
    pix->colorspace = V4L2_COLORSPACE_REC709;
    pix->ycbcr_enc = V4L2_YCBCR_ENC_601;
    pix->quantization = V4L2_QUANTIZATION_LIM_RANGE;
    pix->xfer_func = V4L2_XFER_FUNC_709;
}

static void configure_vui_video_signal(VENC_VUI_VIDEO_SIGNAL_S *video_signal)
{
    memset(video_signal, 0, sizeof(VENC_VUI_VIDEO_SIGNAL_S));
    video_signal->video_signal_type_present_flag = 1;
    video_signal->video_format = 5; // unspecified
    video_signal->video_full_range_flag = 0; // YUV video levels: black=16, white=235
    video_signal->colour_description_present_flag = 1;
    video_signal->colour_primaries = 1; // BT.709 (sRGB desktop)
    video_signal->transfer_characteristics = 1; // BT.709
    video_signal->matrix_coefficients = 6; // BT.601 (SMPTE 170M), as converted by the bridge
}

// Encoder tunables. Defaults are compiled in, overridable via env (read once in
// video_init; inherited by the native subprocess); video_set_encoder_params()
// replaces them at runtime (in memory only), live where rockit allows it.
// video_reset_encoder_params() returns to the defaults when the last session
// ends and on quality-factor changes; the main app restores them when another
// session takes over (the stream keeps running then), so overrides never
// outlive the client that set them.
//
// A static desktop at a low QP makes every IDR large (~150-350 KiB at 1080p),
// so a short GOP resends it several times a second. Default to a long GOP and
// rely on on-demand IDRs (video_request_keyframe) for new sessions and
// receiver PLI/FIR.
#define VENC_PARAMS_COMPILED_DEFAULTS \
    {                                 \
        .min_qp = 18,                 \
        .max_qp = 42,                 \
        .gop_seconds = 60.0,          \
        .aq = false,                  \
        .max_fps = 0,                 \
        .bitrate_kbps = 0,            \
        .max_bitrate_kbps = 0,        \
        .still_qp = 8,                \
        .auto_refresh = true,         \
        .pace_kbps = 0,               \
    }
static jetkvm_venc_params_t venc_params = VENC_PARAMS_COMPILED_DEFAULTS;
// Compiled defaults with env overrides applied (venc_params_load_env).
static jetkvm_venc_params_t venc_params_defaults = VENC_PARAMS_COMPILED_DEFAULTS;
static pthread_mutex_t venc_params_mutex = PTHREAD_MUTEX_INITIALIZER;

static RK_U32 env_u32(const char *name, RK_U32 def, RK_U32 lo, RK_U32 hi)
{
    const char *s = getenv(name);
    if (s == NULL || *s == '\0')
    {
        return def;
    }
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 10);
    if (*end != '\0' || v < lo || v > hi)
    {
        log_notice("ignoring invalid %s=%.32s", name, s);
        return def;
    }
    return (RK_U32)v;
}

// An invalid JETKVM_VENC_GOP_SECONDS falls back to the upstream 0.5 s cadence.
static double env_gop_seconds(double def)
{
    const char *s = getenv("JETKVM_VENC_GOP_SECONDS");
    if (s == NULL || *s == '\0')
    {
        return def;
    }
    char *end = NULL;
    double seconds = strtod(s, &end);
    if (*end != '\0' || !(seconds >= 0.5 && seconds <= 300.0))
    {
        log_notice("ignoring invalid JETKVM_VENC_GOP_SECONDS=%.32s, using 0.5", s);
        return 0.5;
    }
    return seconds;
}

static void venc_params_load_env(void)
{
    jetkvm_venc_params_t *p = &venc_params;
    p->min_qp = env_u32("JETKVM_VENC_MIN_QP", p->min_qp, 8, 40);
    p->max_qp = env_u32("JETKVM_VENC_MAX_QP", p->max_qp > p->min_qp ? p->max_qp : p->min_qp, p->min_qp, 51);
    p->gop_seconds = env_gop_seconds(p->gop_seconds);
    p->aq = env_u32("JETKVM_VENC_AQ", p->aq, 0, 1) == 1;
    p->max_fps = env_u32("JETKVM_VENC_MAX_FPS", p->max_fps, 0, 120);
    p->still_qp = env_u32("JETKVM_VENC_STILL_QP", p->still_qp, 1, 51);
    venc_params_defaults = *p;
}

static jetkvm_venc_params_t venc_get_params(void)
{
    pthread_mutex_lock(&venc_params_mutex);
    jetkvm_venc_params_t p = venc_params;
    pthread_mutex_unlock(&venc_params_mutex);
    return p;
}

static bool venc_params_valid(const jetkvm_venc_params_t *p)
{
    return p->min_qp >= 8 && p->min_qp <= 40 &&
           p->max_qp >= p->min_qp && p->max_qp <= 51 &&
           p->gop_seconds >= 0.5 && p->gop_seconds <= 300.0 &&
           p->still_qp >= 1 && p->still_qp <= 51 &&
           p->max_fps >= 0 && p->max_fps <= 120 &&
           (p->bitrate_kbps == 0 || (p->bitrate_kbps >= 100 && p->bitrate_kbps <= 50000)) &&
           (p->max_bitrate_kbps == 0 || (p->max_bitrate_kbps >= 100 && p->max_bitrate_kbps <= 50000)) &&
           (p->bitrate_kbps == 0 || p->max_bitrate_kbps == 0 || p->max_bitrate_kbps >= p->bitrate_kbps) &&
           (p->pace_kbps == 0 || (p->pace_kbps >= 100 && p->pace_kbps <= 50000));
}

// Frames per second actually encoded: the source rate, capped by max_fps.
static RK_U32 venc_encode_fps(RK_U32 source_fps, int max_fps)
{
    return max_fps > 0 && (RK_U32)max_fps < source_fps ? (RK_U32)max_fps : source_fps;
}

static RK_U32 venc_gop_frames(RK_U32 fps, double seconds)
{
    if (fps == 0)
    {
        return 30;
    }
    // Truncation keeps 0.5 s identical to the upstream fps / 2.
    RK_U32 gop = (RK_U32)(fps * seconds);
    return gop < 1 ? 1 : gop;
}

// Target/max in kbps: explicit overrides, else derived from the quality
// factor (overrides are cleared by video_set_quality_factor).
static void venc_bitrates(const jetkvm_venc_params_t *p, RK_U32 width, RK_U32 height,
                          RK_U32 *bitrate, RK_U32 *max_bitrate)
{
    *bitrate = p->bitrate_kbps > 0 ? (RK_U32)p->bitrate_kbps
                                   : (RK_U32)calculate_bitrate(quality_factor, width, height);
    *max_bitrate = p->max_bitrate_kbps > 0 ? (RK_U32)p->max_bitrate_kbps : *bitrate * 3 / 2;
    if (*max_bitrate < *bitrate)
    {
        *max_bitrate = *bitrate;
    }
}

static void venc_set_rc_attr(VENC_CHN_ATTR_S *stAttr, bool hevc, RK_U32 bitrate, RK_U32 max_bitrate, RK_U32 fps, RK_U32 gop)
{
    RK_U32 min_bitrate = bitrate / 2;
    if (min_bitrate < 2) min_bitrate = 2;

    if (hevc) {
        stAttr->stRcAttr.enRcMode = VENC_RC_MODE_H265VBR;
        stAttr->stRcAttr.stH265Vbr.u32BitRate = bitrate;
        stAttr->stRcAttr.stH265Vbr.u32MaxBitRate = max_bitrate;
        stAttr->stRcAttr.stH265Vbr.u32MinBitRate = min_bitrate;
        stAttr->stRcAttr.stH265Vbr.u32Gop = gop;
        stAttr->stRcAttr.stH265Vbr.u32StatTime = 2;
        stAttr->stRcAttr.stH265Vbr.u32SrcFrameRateNum = fps;
        stAttr->stRcAttr.stH265Vbr.u32SrcFrameRateDen = 1;
        stAttr->stRcAttr.stH265Vbr.fr32DstFrameRateNum = fps;
        stAttr->stRcAttr.stH265Vbr.fr32DstFrameRateDen = 1;
    } else {
        stAttr->stRcAttr.enRcMode = VENC_RC_MODE_H264VBR;
        stAttr->stRcAttr.stH264Vbr.u32BitRate = bitrate;
        stAttr->stRcAttr.stH264Vbr.u32MaxBitRate = max_bitrate;
        stAttr->stRcAttr.stH264Vbr.u32MinBitRate = min_bitrate;
        stAttr->stRcAttr.stH264Vbr.u32Gop = gop;
        stAttr->stRcAttr.stH264Vbr.u32StatTime = 2;
        stAttr->stRcAttr.stH264Vbr.u32SrcFrameRateNum = fps;
        stAttr->stRcAttr.stH264Vbr.u32SrcFrameRateDen = 1;
        stAttr->stRcAttr.stH264Vbr.fr32DstFrameRateNum = fps;
        stAttr->stRcAttr.stH264Vbr.fr32DstFrameRateDen = 1;
    }
}

// The largest encoded frame the main app accepts (internal/native/proxy.go
// maxFrameSize): a larger one would end the native process.
#define VENC_MAX_FRAME_BYTES (6u << 20)

static void populate_venc_attr(VENC_CHN_ATTR_S *stAttr, bool hevc, RK_U32 bitrate, RK_U32 max_bitrate, RK_U32 width, RK_U32 height, RK_U32 fps, RK_U32 gop)
{
    memset(stAttr, 0, sizeof(VENC_CHN_ATTR_S));

    venc_set_rc_attr(stAttr, hevc, bitrate, max_bitrate, fps, gop);
    stAttr->stVencAttr.enType = hevc ? RK_VIDEO_ID_HEVC : RK_VIDEO_ID_AVC;
    stAttr->stVencAttr.u32Profile = hevc ? H265E_PROFILE_MAIN : H264E_PROFILE_HIGH;
    stAttr->stVencAttr.enPixelFormat = RK_FMT_YUV422_YUYV;
    stAttr->stVencAttr.u32PicWidth = width;
    stAttr->stVencAttr.u32PicHeight = height;
    stAttr->stVencAttr.u32VirWidth = venc_vir_width(width);
    stAttr->stVencAttr.u32VirHeight = RK_ALIGN_16(height);
    stAttr->stVencAttr.u32StreamBufCnt = 3;
    // Twice the raw 4:2:0 size: a near-lossless refresh of a busy screen can
    // approach the raw size (internal/native/proxy.go's maxFrameSize matches).
    const RK_U32 buf_size = width * height * 2;
    stAttr->stVencAttr.u32BufSize = buf_size < VENC_MAX_FRAME_BYTES ? buf_size : VENC_MAX_FRAME_BYTES;
    stAttr->stVencAttr.enMirror = MIRROR_NONE;
}

static void venc_configure_limited_range_vui(int codec)
{
    int32_t ret;

    if (codec == 1)
    {
        VENC_H265_VUI_S stH265Vui;
        memset(&stH265Vui, 0, sizeof(VENC_H265_VUI_S));
        ret = RK_MPI_VENC_GetH265Vui(VENC_CHANNEL, &stH265Vui);
        if (ret != RK_SUCCESS)
        {
            log_warn("RK_MPI_VENC_GetH265Vui failed: %#x", ret);
            return;
        }
        configure_vui_video_signal(&stH265Vui.stVuiVideoSignal);
        ret = RK_MPI_VENC_SetH265Vui(VENC_CHANNEL, &stH265Vui);
        if (ret != RK_SUCCESS)
        {
            log_warn("RK_MPI_VENC_SetH265Vui failed: %#x", ret);
            return;
        }
    }
    else
    {
        VENC_H264_VUI_S stH264Vui;
        memset(&stH264Vui, 0, sizeof(VENC_H264_VUI_S));
        ret = RK_MPI_VENC_GetH264Vui(VENC_CHANNEL, &stH264Vui);
        if (ret != RK_SUCCESS)
        {
            log_warn("RK_MPI_VENC_GetH264Vui failed: %#x", ret);
            return;
        }
        configure_vui_video_signal(&stH264Vui.stVuiVideoSignal);
        ret = RK_MPI_VENC_SetH264Vui(VENC_CHANNEL, &stH264Vui);
        if (ret != RK_SUCCESS)
        {
            log_warn("RK_MPI_VENC_SetH264Vui failed: %#x", ret);
            return;
        }
    }

    log_notice("configured VENC VUI as limited-range, BT.601 matrix, BT.709 primaries/transfer");
}

// Re-encode any frame above this size. Still refreshes set their QP per block
// (an ROI), which the re-encode cannot raise; the stream buffer and
// internal/native/proxy.go's maxFrameSize leave room above it (2 bytes per
// pixel of the largest mode).
#define VENC_SUPER_FRAME_BITS (2560u * 1024u * 8u)

#define VENC_APPLY_QP_LIMITS(p, min_qp, min_iqp, max_qp, max_iqp) \
    do                                                   \
    {                                                    \
        (p).u32MinQp = (min_qp);                         \
        (p).u32MinIQp = (min_iqp);                       \
        (p).u32FrmMinQp = (min_qp);                      \
        (p).u32FrmMinIQp = (min_iqp);                    \
        (p).u32MaxQp = (max_qp);                         \
        (p).u32FrmMaxQp = (max_qp);                      \
        (p).u32MaxIQp = (max_iqp);                       \
        (p).u32FrmMaxIQp = (max_iqp);                    \
    } while (0)

// Rockchip defaults pin the frame-level QP floor at ~26-28 and apply
// texture-adaptive QP (up to +8 on high-texture blocks, i.e. text), so desktop
// text stays soft at any bitrate. Lower the floor and flatten AQ so the VBR
// bitrate target decides quality. Used at channel creation and for live
// updates; returns false if any step failed (logged as error: the native
// process logs at ERROR by default).
static VENC_RC_PARAM2_S venc_default_rc2; // Rockchip AQ defaults of the channel
static bool venc_default_rc2_valid = false;

static bool venc_configure_rc_for_desktop(const jetkvm_venc_params_t *p, bool hevc)
{
    const RK_U32 min_qp = p->min_qp;
    // Keyframes may go down to still_qp: the still refresh is one (the
    // encoder clamps ROI QPs to the frame type's floor). Other keyframes
    // get the lower floor too; on a still desktop a PLI keyframe measured
    // ~20% larger. Moving the floor per refresh would restart rate control.
    const RK_U32 min_iqp = p->still_qp < p->min_qp ? p->still_qp : p->min_qp;
    const RK_U32 max_qp = p->max_qp;
    const RK_U32 max_iqp = max_qp >= min_qp + 2 ? max_qp - 2 : max_qp;
    bool ok = true;
    int32_t ret;

    VENC_RC_PARAM_S stRcParam;
    memset(&stRcParam, 0, sizeof(stRcParam));
    ret = RK_MPI_VENC_GetRcParam(VENC_CHANNEL, &stRcParam);
    if (ret == RK_SUCCESS)
    {
        if (hevc)
        {
            VENC_APPLY_QP_LIMITS(stRcParam.stParamH265, min_qp, min_iqp, max_qp, max_iqp);
        }
        else
        {
            VENC_APPLY_QP_LIMITS(stRcParam.stParamH264, min_qp, min_iqp, max_qp, max_iqp);
        }
        ret = RK_MPI_VENC_SetRcParam(VENC_CHANNEL, &stRcParam);
    }
    if (ret != RK_SUCCESS)
    {
        log_error("VENC QP limits not applied: %#x", ret);
        ok = false;
    }

    if (venc_default_rc2_valid)
    {
        VENC_RC_PARAM2_S stRcParam2 = venc_default_rc2;
        if (!p->aq)
        {
            // Zero QP steps => uniform QP per frame; the texture thresholds
            // (u32ThrdI/P) become irrelevant. Zeroing thresholds instead would
            // push every block into the top (+8) bucket.
            memset(stRcParam2.s32AqStepI, 0, sizeof(stRcParam2.s32AqStepI));
            memset(stRcParam2.s32AqStepP, 0, sizeof(stRcParam2.s32AqStepP));
            stRcParam2.u32RowQpDelta = 0;
            stRcParam2.u32RowIQpDelta = 0;
        }
        ret = RK_MPI_VENC_SetRcParam2(VENC_CHANNEL, &stRcParam2);
        if (ret != RK_SUCCESS)
        {
            log_error("VENC AQ setting not applied: %#x", ret);
            ok = false;
        }
    }
    else
    {
        log_error("VENC AQ setting not applied: channel defaults unknown");
        ok = false;
    }

    log_notice("configured VENC RC: qp %u-%u (I %u-%u), aq %s%s",
               min_qp, max_qp, min_iqp, max_iqp, p->aq ? "rockchip default" : "off", ok ? "" : " (with errors)");
    return ok;
}

static void venc_configure_super_frame(void)
{
    VENC_SUPERFRAME_CFG_S stSuperFrm;
    memset(&stSuperFrm, 0, sizeof(stSuperFrm));
    stSuperFrm.enSuperFrmMode = SUPERFRM_REENCODE;
    stSuperFrm.u32SuperIFrmBitsThr = VENC_SUPER_FRAME_BITS;
    stSuperFrm.u32SuperPFrmBitsThr = VENC_SUPER_FRAME_BITS;
    stSuperFrm.u32SuperBFrmBitsThr = VENC_SUPER_FRAME_BITS;
    stSuperFrm.enRcPriority = VENC_RC_PRIORITY_FRAMEBITS_FIRST;
    int32_t ret = RK_MPI_VENC_SetSuperFrameStrategy(VENC_CHANNEL, &stSuperFrm);
    if (ret != RK_SUCCESS)
    {
        log_error("RK_MPI_VENC_SetSuperFrameStrategy failed: %#x", ret);
    }
}

pthread_t *venc_read_thread = NULL;
volatile bool venc_running = false;
// Guards venc_running and venc_live. Held across channel creation and every
// call that touches the running channel from another thread (IDR requests,
// live parameter updates), so none of them races RK_MPI_VENC_DestroyChn and a
// parameter change either precedes the creation snapshot or is applied live.
static pthread_mutex_t venc_state_mutex = PTHREAD_MUTEX_INITIALIZER;

// ---- early encode: upstream's (#2011), with the fork's timing (D11) ----
#define ENCODE_LEAD_WINDOW 64
// The encoder's prefetch (~0.7 ms measured) plus 1.3 ms (D11).
#define ENCODE_LEAD_GUARD_US 2000
#define ENCODE_LEAD_MAX_JITTER_US 1000
#define ENCODE_LEAD_SETTLE_FRAMES 8

typedef struct
{
    RK_U64 values[ENCODE_LEAD_WINDOW];
    unsigned count;
} min_window_t;

static void min_window_add(min_window_t *window, RK_U64 value)
{
    window->values[window->count++ % ENCODE_LEAD_WINDOW] = value;
}

static RK_U64 min_window_get(const min_window_t *window)
{
    unsigned n = window->count < ENCODE_LEAD_WINDOW ? window->count : ENCODE_LEAD_WINDOW;
    RK_U64 result = UINT64_MAX;
    for (unsigned i = 0; i < n; i++)
    {
        if (window->values[i] < result)
            result = window->values[i];
    }
    return result;
}

#define ENCODE_SENT_SLOTS 16
static _Atomic RK_U64 encode_sent_pts[ENCODE_SENT_SLOTS];
static _Atomic RK_U64 encode_sent_us[ENCODE_SENT_SLOTS];
// The fastest recent encode by frame type (D11): keyframes encode about 2 ms
// faster than P-frames (no motion search), and with a long GOP one is rarely
// among the last ENCODE_LEAD_WINDOW frames. 0: not known yet.
static _Atomic RK_U64 encode_min_p_us;
static _Atomic RK_U64 encode_min_i_us;
// Frames handed to the encoder whose bitstream has not come out yet (D13).
static atomic_int encode_in_flight;

static RK_U64 encode_sent_at(RK_U64 pts)
{
    for (int i = 0; i < ENCODE_SENT_SLOTS; i++)
    {
        if (atomic_load(&encode_sent_pts[i]) == pts)
            return atomic_load(&encode_sent_us[i]);
    }
    return 0;
}

static void set_realtime_priority(const char *name)
{
    struct sched_param param = {.sched_priority = 20};
    int err = pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);
    if (err != 0)
        log_warn("failed to raise the priority of the %s thread: %s", name, strerror(err));
}

static int32_t send_frame(VIDEO_FRAME_INFO_S *frame, MB_BLK blk, RK_U64 pts, uint32_t num)
{
    frame->stVFrame.pMbBlk = blk;
    frame->stVFrame.u32TimeRef = num;
    frame->stVFrame.u64PTS = pts;
    const RK_U64 t0 = get_us();
    atomic_store(&encode_sent_us[num % ENCODE_SENT_SLOTS], t0);
    atomic_store(&encode_sent_pts[num % ENCODE_SENT_SLOTS], pts);
    atomic_fetch_add(&encode_in_flight, 1);
    int32_t ret = RK_MPI_VENC_SendFrame(VENC_CHANNEL, frame, 2000);
    if (ret != RK_SUCCESS)
    {
        log_warn("RK_MPI_VENC_SendFrame failed, trying again: %#x", ret);
        usleep(1000);
        ret = RK_MPI_VENC_SendFrame(VENC_CHANNEL, frame, 2000);
    }
    if (ret != RK_SUCCESS)
    {
        log_error("RK_MPI_VENC_SendFrame failed: %#x", ret);
        atomic_fetch_sub(&encode_in_flight, 1);
        return ret;
    }
    if (tm_on())
    {
        const RK_U64 t1 = get_us();
        pthread_mutex_lock(&tm_mutex);
        tm_add(&tm_send, (uint32_t)(t1 - t0));
        pthread_mutex_unlock(&tm_mutex);
    }
    return ret;
}

typedef struct
{
    RK_U64 start_us;
    RK_U64 last_start_us;
    uint32_t last_sequence;
    RK_U64 period_us;
    unsigned settled;
    min_window_t scanout;
} frame_clock_t;

static void frame_clock_update(frame_clock_t *clock, RK_U64 start_us, RK_U64 done_us, uint32_t sequence)
{
    uint32_t frames = sequence - clock->last_sequence;
    RK_U64 last = clock->last_start_us;
    clock->last_start_us = start_us;
    clock->last_sequence = sequence;
    if (done_us > start_us)
        min_window_add(&clock->scanout, done_us - start_us);
    if (last == 0 || start_us <= last || frames == 0 || frames > 4)
    {
        clock->settled = 0;
        clock->start_us = start_us;
        return;
    }
    RK_S64 measured = (RK_S64)(start_us - last) / frames;
    if (clock->period_us == 0 || llabs(measured - (RK_S64)clock->period_us) > 2 * ENCODE_LEAD_MAX_JITTER_US)
    {
        clock->period_us = measured;
        clock->start_us = start_us;
        clock->settled = 0;
        return;
    }
    clock->period_us += (measured - (RK_S64)clock->period_us) / 16;
    RK_S64 error = (RK_S64)start_us - (RK_S64)(clock->start_us + clock->period_us * frames);
    if (llabs(error) > ENCODE_LEAD_MAX_JITTER_US)
    {
        clock->start_us = start_us;
        clock->settled = 0;
        return;
    }
    clock->start_us += clock->period_us * frames + error / 8;
    clock->settled++;
}

// JETKVM_EARLY_SUBMIT_US: unset = automatic, 0 = off, N = a fixed offset.
static long early_fixed_us(void)
{
    static long value = -2; // -2: not read yet, -1: automatic
    if (value == -2)
    {
        const char *e = getenv("JETKVM_EARLY_SUBMIT_US");
        value = e != NULL && *e != '\0' ? strtol(e, NULL, 10) : -1;
    }
    return value;
}

// When to hand the encoder the frame that the capture is writing now (D11).
// The clock and the guard against a clock that jumps are upstream's (#2011,
// #2026). The offset after the frame's start is the fork's: the active
// picture time by the mode's line time, minus the fastest recent encode of
// either frame type, plus the guard. An encoder slower than the scan-out
// trails the capture from its first lines on.
static bool frame_clock_next_encode(const frame_clock_t *clock, uint32_t height, RK_U64 *encode_at)
{
    const long fixed = early_fixed_us();
    if (fixed == 0 || clock->settled < ENCODE_LEAD_SETTLE_FRAMES)
        return false;
    RK_U64 offset_us = (RK_U64)(fixed > 0 ? fixed : 0);
    if (fixed < 0)
    {
        const RK_U64 p_us = atomic_load(&encode_min_p_us), i_us = atomic_load(&encode_min_i_us);
        if (p_us == 0)
            return false;
        // Until a keyframe has been seen, take one for 2.5 ms faster.
        RK_U64 encode_us = p_us;
        if (i_us == 0)
            encode_us = p_us > 2500 ? p_us - 2500 : 0;
        else if (i_us < p_us)
            encode_us = i_us;
        const RK_U64 active_us = detected_line_ns != 0 ? (RK_U64)height * detected_line_ns / 1000
                                                       : min_window_get(&clock->scanout);
        offset_us = (active_us > encode_us ? active_us - encode_us : 0) + ENCODE_LEAD_GUARD_US;
        early_eP = (uint32_t)p_us;
        early_eI = (uint32_t)i_us;
    }
    early_off = 0;
    if (offset_us + 1000 > clock->period_us)
        return false; // no time left to gain
    early_off = (uint32_t)offset_us;
    *encode_at = clock->start_us + clock->period_us + offset_us;
    return true;
}

// ---- end early encode ----

// What the running channel is configured with.
static struct
{
    jetkvm_venc_params_t params;
    bool hevc;
    RK_U32 width;
    RK_U32 height;
    RK_U32 source_fps;
    volatile RK_U32 encode_fps; // also read lock-free by the capture loop
    volatile RK_U32 pace_kbps;  // frame pacing (D18), also read lock-free by the capture loop
    RK_U32 rc_fps;    // rate control's frame rate, fixed per channel (venc_set_rc_attr_live)
    RK_U32 gop;       // nominal GOP length
    RK_U32 gop_nudge; // 0/1 frame added by the keyframe GOP-nudge fallback
    RK_U32 bitrate;
    RK_U32 max_bitrate;
} venc_live;

// Frame pacing (D18). Each encoded frame's bytes go into a bucket that drains
// at pace_kbps; while it holds more than PACE_WINDOW_US of that rate, the
// capture loop leaves the next captured frame out, before the encoder, so no
// reference is lost. Frames smaller than their share go out at the full rate
// (a key's echo, the pointer); a run of large ones (scrolling, a window
// switch) thins out instead of queueing in the send path behind them, where
// every frame waited as long and arrived stale. A keyframe drains through
// the bucket like any frame: the frames after it are left out until the link
// had the time to carry it. 0 = off: frames are dropped only by max_fps.
#define PACE_WINDOW_US 40000
static pthread_mutex_t pace_mutex = PTHREAD_MUTEX_INITIALIZER;
static double pace_bytes; // in the bucket at pace_at_us
static RK_U64 pace_at_us;

// Both threads read the clock before they take pace_mutex, so a call may
// come with an older time than the last: it drains nothing.
static void pace_drain_locked(RK_U64 now_us, RK_U32 kbps)
{
    if (now_us <= pace_at_us)
        return;
    pace_bytes -= (double)(now_us - pace_at_us) * kbps / 8000.0;
    if (pace_bytes < 0)
        pace_bytes = 0;
    pace_at_us = now_us;
}

static void pace_reset(void)
{
    pthread_mutex_lock(&pace_mutex);
    pace_bytes = 0;
    pace_at_us = 0;
    pthread_mutex_unlock(&pace_mutex);
}

// An encoded frame of len bytes left the encoder at now_us.
static void pace_note(RK_U64 now_us, size_t len)
{
    const RK_U32 kbps = venc_live.pace_kbps;
    if (kbps == 0)
        return;
    pthread_mutex_lock(&pace_mutex);
    pace_drain_locked(now_us, kbps);
    pace_bytes += (double)len;
    pthread_mutex_unlock(&pace_mutex);
}

// Whether a frame captured now may go to the encoder.
static bool pace_allows(RK_U64 now_us)
{
    const RK_U32 kbps = venc_live.pace_kbps;
    if (kbps == 0)
        return true;
    pthread_mutex_lock(&pace_mutex);
    pace_drain_locked(now_us, kbps);
    const bool ok = pace_bytes <= (double)PACE_WINDOW_US * kbps / 8000.0;
    pthread_mutex_unlock(&pace_mutex);
    return ok;
}

// Still-screen refresh. Encoded frames tell whether the screen changes: a
// still screen gives nearly empty P-frames. After any change, once the
// screen has settled for half a second, one keyframe is encoded at still_qp
// (a whole-frame ROI with absolute QP; keyframes may go that low, P-frames
// stay at min_qp or above), so the still picture becomes near-lossless. The
// P-frames that follow skip unchanged blocks and keep it at no cost.
// P-frames alone never get there: the encoder skips blocks whose residual is
// small, at any QP. Nothing here touches rate control (changing RC
// parameters restarts it, which costs the next moving frames quality),
// except the GOP-nudge keyframe path, used only where RequestIDR does not work.
//
// What counts as a change, measured on a Mac desktop at QP 10: empty
// P-frames are 150-460 bytes depending on the screen, a typed glyph 530-1000,
// a blinking caret a few hundred bytes a second. Each P-frame's cost above
// the empty-frame baseline (the smallest frame of the last one to two
// seconds) plus STILL_NOISE_BYTES feeds two decaying sums: over about three
// seconds it marks the picture dirty at STILL_DIRTY_BYTES (typing gets
// there, a caret does not), over about a tenth of a second it tells when the
// changes have stopped. A frame above a budget/8 (STILL_QUIET_MIN_BYTES at
// least) is a real change. Any other keyframe (session start, packet loss,
// GOP) counts as one too. Refreshes are at least STILL_MIN_INTERVAL_US apart,
// and a refresh above STILL_LARGE_REFRESH (a photo-heavy screen) raises the
// QP of the next ones. Encoder output thread only.
#define STILL_NOISE_BYTES 150
#define STILL_DIRTY_BYTES 2000.0
#define STILL_SETTLED_BYTES 100.0
#define STILL_QUIET_MIN_BYTES 1500
#define STILL_MIN_INTERVAL_US 1500000
#define STILL_REFRESH_MAX_FRAMES 8
// P-frames encoded while the ROI was still on belong to the refresh.
#define STILL_COOLDOWN_FRAMES 4
#define STILL_ROI_INDEX 7
// A refresh above the large size raises the QP of the next ones, one below
// the small size lowers it again: at most a second of the target bitrate, and
// never above STILL_LARGE_REFRESH (a slow link must not stall behind it).
#define STILL_LARGE_REFRESH (1536u * 1024u)
#define STILL_LARGE_REFRESH_MIN (256u * 1024u)
#define STILL_BOOST_STEP 6
#define STILL_BOOST_MAX 24
// A keyframe soon after a refresh is most likely a receiver repairing a loss
// in it (PLI): it does not count as a change, and the refreshes back off (the
// interval doubles, up to 16 times) until the picture really changes.
#define STILL_REPAIR_WINDOW_US 2000000
#define STILL_BACKOFF_MAX 4

static struct
{
    unsigned quiet;      // frames since the last real change
    bool dirty;          // the picture changed since the last refresh
    double window;       // decaying sum of change bytes over ~3 s
    double recent;       // decaying sum over ~0.1 s
    size_t floor_now;    // smallest P-frame of this baseline window
    size_t floor_prev;   // ... and of the previous one
    unsigned floor_frames;
    unsigned refreshing; // frames encoded since the refresh started (0 = none)
    bool roi_on;         // the ROI is set (also if turning it off failed)
    unsigned cooldown;   // frames still to ignore after a refresh
    int boost;           // added to still_qp after large refreshes
    unsigned backoff;    // the refresh interval is STILL_MIN_INTERVAL_US << backoff
    int kf_path;         // keyframe path of the current refresh
    uint64_t last_refresh_us;
    uint64_t refresh_done_us; // when the last refresh's keyframe came out
    bool roi_warned;
} still;

static void still_reset(void)
{
    memset(&still, 0, sizeof(still));
    still.floor_now = SIZE_MAX;
    still.floor_prev = SIZE_MAX;
}

// Client-driven refresh (D13). video_refresh_regions queues a request; the
// encoder output thread applies it right after a frame came out, before the
// next one has usually reached the encoder: up to REGION_MAX forced-intra
// ROIs at an absolute QP (the encoder clamps it to the P-frame floor, min_qp)
// for the next `frames` encoded frames, not counting frames that were already
// in the encoder, or without rects a full refresh (the still refresh without
// its gating). A request waits while a still refresh is in progress, and
// replaces the active one. Guarded by venc_state_mutex; reset with the
// channel, which drops its ROIs.
#define REGION_MAX 6 // ROI indexes 0-5 (STILL_ROI_INDEX is the still refresh's)
#define REGION_MAX_FRAMES 4

static struct
{
    bool pending;   // a request waits for the next frame
    unsigned count; // its rects; 0 = a full refresh
    RECT_S rects[REGION_MAX];
    int qp;
    unsigned frames;
    unsigned on;   // ROIs set, a bit per index (also if turning one off failed)
    unsigned want; // ROIs of the active request
    unsigned skip; // frames that were in the encoder when it was applied
    unsigned left; // frames still to come out with its ROIs
} region;

static RECT_S venc_frame_rect(void)
{
    return (RECT_S){.s32X = 0, .s32Y = 0, .u32Width = venc_live.width, .u32Height = venc_live.height};
}

// Caller holds venc_state_mutex with venc_running set.
static bool venc_set_roi_locked(unsigned index, bool enable, int qp, bool intra, RECT_S rect)
{
    VENC_ROI_ATTR_S roi;
    memset(&roi, 0, sizeof(roi));
    roi.u32Index = index;
    roi.bEnable = enable ? RK_TRUE : RK_FALSE;
    roi.bAbsQp = RK_TRUE;
    roi.s32Qp = qp;
    roi.bIntra = intra ? RK_TRUE : RK_FALSE;
    roi.stRect = rect;
    const int32_t ret = RK_MPI_VENC_SetRoiAttr(VENC_CHANNEL, &roi);
    if (ret != RK_SUCCESS)
    {
        log_error("VENC ROI %u %s failed: %#x", index, enable ? "on" : "off", ret);
        return false;
    }
    return true;
}

// Caller holds venc_state_mutex with venc_running set.
static bool still_set_roi_locked(bool enable, int qp)
{
    return venc_set_roi_locked(STILL_ROI_INDEX, enable, qp, false, venc_frame_rect());
}

// Encoder output thread, after a frame came out; caller holds
// venc_state_mutex with venc_running set. Counts the frame against the active
// request, applies a pending one unless a still refresh is in progress, and
// turns off the ROIs no longer wanted (retried every frame if that fails).
// Returns the QP of a full refresh to start, 0 for none.
static int region_on_frame_locked(bool still_idle)
{
    if (region.left > 0)
    {
        if (region.skip > 0)
            region.skip--;
        else if (--region.left == 0)
            region.want = 0;
    }
    int full_qp = 0;
    if (region.pending && still_idle)
    {
        region.pending = false;
        region.want = 0;
        for (unsigned i = 0; i < region.count; i++)
        {
            if (venc_set_roi_locked(i, true, region.qp, true, region.rects[i]))
                region.want |= 1u << i;
        }
        region.on |= region.want;
        const int in_flight = atomic_load(&encode_in_flight);
        region.skip = in_flight > 0 ? (unsigned)in_flight : 0;
        region.left = region.want != 0 ? region.frames : 0;
        if (region.count == 0)
            full_qp = region.qp;
    }
    const unsigned stale = region.on & ~region.want;
    for (unsigned i = 0; i < REGION_MAX; i++)
    {
        if ((stale & (1u << i)) && venc_set_roi_locked(i, false, 0, false, venc_frame_rect()))
            region.on &= ~(1u << i);
    }
    return full_qp;
}

// Takes venc_state_mutex itself (defined with the keyframe paths). Returns
// the keyframe path used.
static int still_request_keyframe(void);
static void still_keyframe_path_failed(int path);

// Starts a still refresh: the whole-frame ROI at qp and a keyframe request.
// Returns false if the ROI could not be set; the next automatic refresh then
// waits for the refresh interval too, not just a frame.
static bool still_start(int qp)
{
    still.last_refresh_us = get_us();
    pthread_mutex_lock(&venc_state_mutex);
    const bool started = venc_running && still_set_roi_locked(true, qp);
    if (started)
        still.roi_on = true;
    pthread_mutex_unlock(&venc_state_mutex);
    if (!started)
        return false;
    still.kf_path = still_request_keyframe();
    still.refreshing = 1;
    still.dirty = false;
    still.window = 0;
    still.recent = 0;
    return true;
}

// Called for every encoded frame with its size, after the frame went out.
static void still_on_frame(size_t len, bool idr)
{
    pthread_mutex_lock(&venc_state_mutex);
    const bool running = venc_running;
    const RK_U32 fps = venc_live.encode_fps > 0 ? venc_live.encode_fps : 60;
    const size_t per_second = (size_t)venc_live.bitrate * 1000 / 8;
    const size_t budget = per_second / fps;
    const int still_qp = venc_live.params.still_qp, min_qp = venc_live.params.min_qp;
    const bool auto_refresh = venc_live.params.auto_refresh;
    const bool ending = still.refreshing > 0 && (idr || still.refreshing + 1 > STILL_REFRESH_MAX_FRAMES);
    // Turn the ROI off once the refresh is out; retried every frame if the
    // call fails (a lingering whole-frame absolute QP would pin every frame).
    if (still.roi_on && (ending || still.refreshing == 0) && running && still_set_roi_locked(false, 0))
    {
        still.roi_on = false;
    }
    const int full_qp = running ? region_on_frame_locked(still.refreshing == 0) : 0;
    pthread_mutex_unlock(&venc_state_mutex);

    if (full_qp > 0)
    {
        still_start(full_qp);
        return;
    }
    if (still.refreshing > 0)
    {
        still.refreshing++;
        if (!ending)
        {
            return;
        }
        if (idr)
        {
            size_t large = per_second < STILL_LARGE_REFRESH ? per_second : STILL_LARGE_REFRESH;
            if (large < STILL_LARGE_REFRESH_MIN)
                large = STILL_LARGE_REFRESH_MIN;
            if (len > large && still.boost < STILL_BOOST_MAX)
                still.boost += STILL_BOOST_STEP;
            else if (len < large / 2 && still.boost > 0)
                still.boost -= STILL_BOOST_STEP;
            still.refresh_done_us = get_us();
            log_info("still refresh: keyframe %u bytes", (unsigned)len);
        }
        else
        {
            still_keyframe_path_failed(still.kf_path);
        }
        still.refreshing = 0;
        still.quiet = 0;
        still.cooldown = STILL_COOLDOWN_FRAMES;
        return;
    }
    if (still.cooldown > 0 && !idr)
    {
        still.cooldown--;
        return;
    }
    if (idr)
    {
        still.quiet = 0;
        if (get_us() - still.refresh_done_us < STILL_REPAIR_WINDOW_US)
        {
            if (still.backoff < STILL_BACKOFF_MAX)
                still.backoff++;
            return;
        }
        still.dirty = true;
        return;
    }

    // Empty-frame baseline over one to two seconds.
    if (len < still.floor_now)
        still.floor_now = len;
    if (++still.floor_frames >= fps)
    {
        still.floor_prev = still.floor_now;
        still.floor_now = SIZE_MAX;
        still.floor_frames = 0;
    }
    const size_t floor = still.floor_now < still.floor_prev ? still.floor_now : still.floor_prev;
    const double change = floor != SIZE_MAX && len > floor + STILL_NOISE_BYTES ? (double)(len - floor - STILL_NOISE_BYTES) : 0.0;
    still.window = still.window * (1.0 - 1.0 / (3.0 * fps)) + change;
    still.recent = still.recent * 0.9 + change;
    const size_t quiet_max = budget / 8 > STILL_QUIET_MIN_BYTES ? budget / 8 : STILL_QUIET_MIN_BYTES;
    if (len >= quiet_max)
    {
        still.quiet = 0;
        still.dirty = true;
        still.backoff = 0;
        return;
    }
    if (still.window >= STILL_DIRTY_BYTES)
    {
        still.dirty = true;
        still.backoff = 0;
    }
    // Without auto_refresh the tracking above goes on; only the start waits
    // for a client (video_refresh_regions).
    if (!still.dirty || ++still.quiet < fps / 2 || still.recent >= STILL_SETTLED_BYTES || still_qp >= min_qp ||
        !auto_refresh || !running)
    {
        return;
    }
    if (get_us() - still.last_refresh_us < ((uint64_t)STILL_MIN_INTERVAL_US << still.backoff))
    {
        return;
    }
    const int qp = still_qp + still.boost < min_qp ? still_qp + still.boost : min_qp;
    if (!still_start(qp) && !still.roi_warned)
    {
        still.roi_warned = true;
        log_notice("still refresh: the ROI could not be set; retrying at the refresh interval (logged once)");
    }
}

static void venc_set_running(bool running)
{
    pthread_mutex_lock(&venc_state_mutex);
    venc_running = running;
    pthread_mutex_unlock(&venc_state_mutex);
}

static int32_t venc_start(RK_U32 width, RK_U32 height, RK_U32 source_fps)
{
    int32_t ret;
    VENC_CHN_ATTR_S stAttr;

    pthread_mutex_lock(&venc_state_mutex);
    const jetkvm_venc_params_t params = venc_get_params();
    venc_live.params = params;
    venc_live.hevc = codec_type == 1;
    venc_codec_type = venc_live.hevc ? 1 : 0;
    venc_width = width;
    venc_height = height;
    venc_live.width = width;
    venc_live.height = height;
    venc_live.source_fps = source_fps;
    venc_live.encode_fps = venc_encode_fps(source_fps, params.max_fps);
    venc_live.pace_kbps = params.pace_kbps;
    pace_reset();
    venc_live.rc_fps = venc_live.encode_fps;
    venc_live.gop = venc_gop_frames(venc_live.encode_fps, params.gop_seconds);
    venc_live.gop_nudge = 0;
    venc_bitrates(&params, width, height, &venc_live.bitrate, &venc_live.max_bitrate);
    still_reset();
    memset(&region, 0, sizeof(region));

    populate_venc_attr(&stAttr, venc_live.hevc, venc_live.bitrate, venc_live.max_bitrate, width, height,
                       venc_live.encode_fps, venc_live.gop);
    ret = RK_MPI_VENC_CreateChn(VENC_CHANNEL, &stAttr);
    if (ret != RK_SUCCESS)
    {
        RK_LOGE("error RK_MPI_VENC_CreateChn, %d", ret);
        goto out;
    }
    log_notice("configured VENC GOP: %u frames (%.1f s at %u of %u fps), bitrate %u kbps (max %u)",
               venc_live.gop, params.gop_seconds, venc_live.encode_fps, source_fps,
               venc_live.bitrate, venc_live.max_bitrate);

    venc_configure_limited_range_vui(venc_live.hevc ? 1 : 0);
    venc_default_rc2_valid = RK_MPI_VENC_GetRcParam2(VENC_CHANNEL, &venc_default_rc2) == RK_SUCCESS;
    venc_configure_rc_for_desktop(&params, venc_live.hevc);
    venc_configure_super_frame();

    VENC_RECV_PIC_PARAM_S stRecvParam;
    memset(&stRecvParam, 0, sizeof(VENC_RECV_PIC_PARAM_S));
    stRecvParam.s32RecvPicNum = -1;
    ret = RK_MPI_VENC_StartRecvFrame(VENC_CHANNEL, &stRecvParam);
    if (ret != RK_SUCCESS)
    {
        RK_LOGE("error RK_MPI_VENC_StartRecvFrame, %d", ret);
        goto out;
    }
    venc_running = true;

out:
    pthread_mutex_unlock(&venc_state_mutex);
    if (ret != RK_SUCCESS)
    {
        return ret;
    }

    // The reader starts below: nothing of an earlier channel counts.
    atomic_store(&encode_min_p_us, 0);
    atomic_store(&encode_min_i_us, 0);
    atomic_store(&encode_in_flight, 0);
    venc_read_thread = malloc(sizeof(pthread_t));
    if (pthread_create(venc_read_thread, NULL, venc_read_stream, NULL) != 0)
    {
        RK_LOGE("Failed to create venc_read_thread");
        return RK_FAILURE;
    }

    return RK_SUCCESS;
}

// Scaled rate-control bitrates stay below this; beyond it a live change
// returns false and the channel is recreated at the new frame rate instead.
#define VENC_RC_MAX_KBPS 200000u

// Rate attributes for a running channel. Rate control keeps the frame rate
// the channel was created with: a live change of it makes rockit reprogram the
// encoder's input stride in pixels instead of bytes (packed YUV 4:2:2), and
// the kernel then drops every frame ("frame info no equal set drop") until the
// channel is recreated. The capture loop drops frames to encode_fps, and the
// bitrates are scaled so that their per-second targets hold. Returns false if
// the scaled bitrates would be out of range.
static bool venc_set_rc_attr_live(VENC_CHN_ATTR_S *stAttr, RK_U32 bitrate, RK_U32 max_bitrate,
                                  RK_U32 encode_fps, RK_U32 gop)
{
    const RK_U32 rc_fps = venc_live.rc_fps;
    const RK_U32 fps = encode_fps > 0 ? encode_fps : rc_fps;
    const uint64_t rc_bitrate = (uint64_t)bitrate * rc_fps / fps;
    const uint64_t rc_max_bitrate = (uint64_t)max_bitrate * rc_fps / fps;
    if (rc_bitrate > VENC_RC_MAX_KBPS || rc_max_bitrate > VENC_RC_MAX_KBPS)
    {
        return false;
    }
    venc_set_rc_attr(stAttr, venc_live.hevc, (RK_U32)rc_bitrate, (RK_U32)rc_max_bitrate, rc_fps, gop);
    return true;
}

// Applies p to the running channel without recreating it; caller holds
// venc_state_mutex with venc_running set. Bitrate/QP/AQ changes leave the GOP
// alone; a GOP-length change makes MPP (under rockit) resend SPS/PPS with an
// IDR (mpp_enc_proc_rc_cfg -> enc_set_resend_hdr). Returns false on any
// failure so the caller can fall back to a stream restart.

static bool venc_apply_live_locked(const jetkvm_venc_params_t *p)
{
    const RK_U32 encode_fps = venc_encode_fps(venc_live.source_fps, p->max_fps);
    // The GOP counts the channel's frames (its rate control's rate), not the
    // encoded ones: a GOP length change makes MPP send an IDR, so counting
    // encoded frames cost a keyframe on every frame rate change (D18).
    const RK_U32 gop = venc_gop_frames(venc_live.rc_fps, p->gop_seconds);
    RK_U32 bitrate, max_bitrate;
    venc_bitrates(p, venc_live.width, venc_live.height, &bitrate, &max_bitrate);

    if (bitrate != venc_live.bitrate || max_bitrate != venc_live.max_bitrate ||
        encode_fps != venc_live.encode_fps || gop != venc_live.gop)
    {
        VENC_CHN_ATTR_S stAttr;
        memset(&stAttr, 0, sizeof(stAttr));
        int32_t ret = RK_MPI_VENC_GetChnAttr(VENC_CHANNEL, &stAttr);
        if (ret == RK_SUCCESS)
        {
            if (!venc_set_rc_attr_live(&stAttr, bitrate, max_bitrate, encode_fps, gop + venc_live.gop_nudge))
            {
                log_notice("live VENC rate update out of range at %u of %u fps", encode_fps, venc_live.rc_fps);
                return false;
            }
            ret = RK_MPI_VENC_SetChnAttr(VENC_CHANNEL, &stAttr);
        }
        if (ret != RK_SUCCESS)
        {
            log_error("live VENC rate update failed: %#x", ret);
            return false;
        }
        venc_live.bitrate = bitrate;
        venc_live.max_bitrate = max_bitrate;
        venc_live.gop = gop;
        venc_live.encode_fps = encode_fps;
    }

    if (p->min_qp != venc_live.params.min_qp || p->max_qp != venc_live.params.max_qp ||
        p->aq != venc_live.params.aq || p->still_qp != venc_live.params.still_qp)
    {
        if (!venc_configure_rc_for_desktop(p, venc_live.hevc))
        {
            return false;
        }
    }

    venc_live.params = *p;
    venc_live.pace_kbps = p->pace_kbps;
    log_notice("applied VENC params live: gop %u frames (%.1f s at %u fps), %u of %u fps, bitrate %u kbps (max %u), pace %d kbps",
               gop, p->gop_seconds, venc_live.rc_fps, encode_fps, venc_live.source_fps, bitrate, max_bitrate, p->pace_kbps);
    return true;
}

static int32_t venc_stop()
{
    venc_set_running(false);

    int32_t ret;
    ret = RK_MPI_VENC_StopRecvFrame(VENC_CHANNEL);
    if (ret != RK_SUCCESS)
    {
        RK_LOGE("Failed to stop receiving frames for VENC_CHANNEL, error code: %d", ret);
        return ret;
    }

    if (venc_read_thread != NULL)
    {
        pthread_join(*venc_read_thread, NULL);
        free(venc_read_thread);
        venc_read_thread = NULL;
    }

    ret = RK_MPI_VENC_DestroyChn(VENC_CHANNEL);
    if (ret != RK_SUCCESS)
    {
        RK_LOGE("Failed to destroy VENC_CHANNEL, error code: %d", ret);
        return ret;
    }

    return RK_SUCCESS;
}

// Encoder output counters, bumped by venc_read_stream for every frame / IDR;
// video_request_keyframe waits on them to verify that a request worked.
static pthread_mutex_t venc_out_mutex = PTHREAD_MUTEX_INITIALIZER;
// Initialised in video_init on CLOCK_MONOTONIC: a wall-clock step (NTP at
// boot) must not stretch or cut the keyframe verification wait.
static pthread_cond_t venc_out_cond;
static uint64_t venc_out_frames = 0;
static uint64_t venc_out_idrs = 0;

// True if the first VCL NAL unit of an Annex-B access unit is an IDR slice.
// Parsed from the bitstream because rockit's pack DataType is not reliable.
static bool annexb_is_idr(const uint8_t *data, size_t len, bool hevc)
{
    const size_t limit = len < 4096 ? len : 4096;
    for (size_t i = 0; i + 3 < limit; i++)
    {
        if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1)
        {
            continue;
        }
        const uint8_t header = data[i + 3];
        if (hevc)
        {
            const uint8_t type = (header >> 1) & 0x3f;
            if (type <= 31) // VCL
            {
                return type == 19 || type == 20; // IDR_W_RADL, IDR_N_LP
            }
        }
        else
        {
            const uint8_t type = header & 0x1f;
            if (type >= 1 && type <= 5) // coded slice
            {
                return type == 5;
            }
        }
        i += 3;
    }
    return false;
}

static bool venc_count_output(const uint8_t *data, size_t len)
{
    const bool idr = annexb_is_idr(data, len, venc_live.hevc);
    pthread_mutex_lock(&venc_out_mutex);
    venc_out_frames++;
    if (idr)
    {
        venc_out_idrs++;
    }
    pthread_cond_broadcast(&venc_out_cond);
    pthread_mutex_unlock(&venc_out_mutex);
    if (idr)
    {
        log_info("VENC IDR frame: %u bytes", (unsigned)len);
    }
    return idr;
}

// MPP forces an IDR and resends SPS/PPS when the GOP length changes
// (mpp_enc_proc_rc_cfg -> enc_set_resend_hdr), so alternate it by one frame.
// Caller holds venc_state_mutex with venc_running set.
static int32_t venc_gop_nudge_locked(void)
{
    VENC_CHN_ATTR_S stAttr;
    memset(&stAttr, 0, sizeof(stAttr));
    int32_t ret = RK_MPI_VENC_GetChnAttr(VENC_CHANNEL, &stAttr);
    if (ret != RK_SUCCESS)
    {
        return ret;
    }
    const RK_U32 nudge = venc_live.gop_nudge ^ 1;
    if (!venc_set_rc_attr_live(&stAttr, venc_live.bitrate, venc_live.max_bitrate, venc_live.encode_fps,
                               venc_live.gop + nudge))
    {
        return RK_FAILURE;
    }
    ret = RK_MPI_VENC_SetChnAttr(VENC_CHANNEL, &stAttr);
    if (ret == RK_SUCCESS)
    {
        venc_live.gop_nudge = nudge;
    }
    return ret;
}

// Keyframe paths in fallback order. This rockit build rejects instant
// RequestIDR with RK_ERR_VENC_NOT_SUPPORT; the non-instant variant returns 0
// even when the encoder ignores it, so every path is verified by watching the
// encoder output for an IDR.
enum
{
    KF_REQUEST_IDR_INSTANT,
    KF_REQUEST_IDR,
    KF_GOP_NUDGE,
    KF_PATH_COUNT
};
static const char *const kf_path_names[KF_PATH_COUNT] = {
    "RK_MPI_VENC_RequestIDR(instant)",
    "RK_MPI_VENC_RequestIDR(non-instant)",
    "RK_MPI_VENC_SetChnAttr GOP nudge",
};
#define KF_VERIFY_FRAMES 6 // encoded frames without an IDR before a path counts as failed
#define KF_NOT_RUNNING 1

static pthread_mutex_t kf_mutex = PTHREAD_MUTEX_INITIALIZER;
// First path to try; the last one that worked. Atomic: the still refresh
// (encoder output thread) reads it.
static atomic_int kf_path = KF_REQUEST_IDR_INSTANT;
static int kf_path_logged = -1;

static int32_t kf_issue(int path, RK_U32 *encode_fps)
{
    int32_t ret = KF_NOT_RUNNING;
    pthread_mutex_lock(&venc_state_mutex);
    // Not running: nothing to do, a (re)created channel starts with an IDR.
    if (venc_running)
    {
        *encode_fps = venc_live.encode_fps;
        switch (path)
        {
        case KF_REQUEST_IDR_INSTANT:
            ret = RK_MPI_VENC_RequestIDR(VENC_CHANNEL, RK_TRUE);
            break;
        case KF_REQUEST_IDR:
            ret = RK_MPI_VENC_RequestIDR(VENC_CHANNEL, RK_FALSE);
            break;
        default:
            ret = venc_gop_nudge_locked();
            break;
        }
    }
    pthread_mutex_unlock(&venc_state_mutex);
    return ret;
}

typedef enum
{
    KF_SEEN,         // an IDR came out
    KF_MISSING,      // KF_VERIFY_FRAMES frames came out, none an IDR
    KF_INCONCLUSIVE, // too few frames (no signal, restart): don't judge the path
} kf_result_t;

static kf_result_t kf_wait_for_idr(uint64_t frames0, uint64_t idrs0, RK_U32 encode_fps)
{
    // Room for KF_VERIFY_FRAMES + 2 frame intervals plus encoder latency.
    const long timeout_ms = 200 + (KF_VERIFY_FRAMES + 2) * 1000L / (encode_fps > 0 ? encode_fps : 1);
    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L)
    {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    kf_result_t result = KF_INCONCLUSIVE;
    pthread_mutex_lock(&venc_out_mutex);
    for (;;)
    {
        if (venc_out_idrs != idrs0)
        {
            result = KF_SEEN;
            break;
        }
        if (venc_out_frames - frames0 >= KF_VERIFY_FRAMES)
        {
            result = KF_MISSING;
            break;
        }
        if (pthread_cond_timedwait(&venc_out_cond, &venc_out_mutex, &deadline) == ETIMEDOUT)
        {
            break;
        }
    }
    pthread_mutex_unlock(&venc_out_mutex);
    return result;
}

int video_request_keyframe()
{
    int32_t status = -1;
    pthread_mutex_lock(&kf_mutex);
    for (int path = atomic_load(&kf_path); path < KF_PATH_COUNT; path++)
    {
        pthread_mutex_lock(&venc_out_mutex);
        const uint64_t frames0 = venc_out_frames;
        const uint64_t idrs0 = venc_out_idrs;
        pthread_mutex_unlock(&venc_out_mutex);

        RK_U32 encode_fps = 0;
        const int32_t ret = kf_issue(path, &encode_fps);
        if (ret == KF_NOT_RUNNING)
        {
            status = 0;
            break;
        }
        if (ret != RK_SUCCESS)
        {
            log_notice("keyframe path %s failed: %#x", kf_path_names[path], ret);
            continue;
        }

        const kf_result_t result = kf_wait_for_idr(frames0, idrs0, encode_fps);
        if (result == KF_MISSING)
        {
            log_notice("keyframe path %s produced no IDR within %d frames",
                       kf_path_names[path], KF_VERIFY_FRAMES);
            continue;
        }
        // Seen, or nothing to judge by (no frames flowing): keep this path.
        atomic_store(&kf_path, path);
        if (result == KF_SEEN && kf_path_logged != path)
        {
            log_notice("keyframe requests use %s", kf_path_names[path]);
            kf_path_logged = path;
        }
        status = 0;
        break;
    }
    if (status != 0)
    {
        log_error("all keyframe paths failed; next request starts over");
        atomic_store(&kf_path, KF_REQUEST_IDR_INSTANT);
    }
    pthread_mutex_unlock(&kf_mutex);
    return status;
}

// The still refresh's keyframe, by the path video_request_keyframe found to
// work, or the next one when that path is rejected outright (this is the
// thread that would see the IDR, so it cannot wait for it). Returns the path
// used; still_on_frame moves kf_path on if no keyframe came of it.
static int still_request_keyframe(void)
{
    for (int path = atomic_load(&kf_path); path < KF_PATH_COUNT; path++)
    {
        RK_U32 encode_fps = 0;
        const int32_t ret = kf_issue(path, &encode_fps);
        if (ret == RK_SUCCESS || ret == KF_NOT_RUNNING)
        {
            return path;
        }
        int expected = path;
        if (path + 1 < KF_PATH_COUNT && atomic_compare_exchange_strong(&kf_path, &expected, path + 1))
        {
            log_notice("keyframe path %s failed: %#x", kf_path_names[path], ret);
        }
    }
    return KF_PATH_COUNT - 1;
}

// A refresh's keyframe request produced no keyframe: the path is accepted but
// ignored (rockit's non-instant RequestIDR returns 0 even then), so later
// requests start at the next one.
static void still_keyframe_path_failed(int path)
{
    static bool last_path_warned = false;
    int expected = path;
    if (path + 1 >= KF_PATH_COUNT)
    {
        if (!last_path_warned)
        {
            last_path_warned = true;
            log_notice("still refresh: no keyframe path produced a keyframe (logged once)");
        }
    }
    else if (atomic_compare_exchange_strong(&kf_path, &expected, path + 1))
    {
        log_notice("still refresh: %s produced no keyframe; using %s", kf_path_names[path], kf_path_names[path + 1]);
    }
}

struct buffer
{
    struct v4l2_plane plane_buffer;
    MB_BLK mb_blk;
};

const int input_buffer_count = 3;

// Capture buffer size, so the largest mode at 2 bytes per pixel (YUYV):
// 8 MiB fits 4.19 megapixels, e.g. 3008x1268 or 2560x1600, which the bridge
// carries at up to 30 Hz (its slow CSI link). Upstream sized them for
// 1920x1080 (6,220,800 bytes). The three buffers come out of the 48 MiB video
// CMA; at the largest mode the encoder's references and stream buffer add
// about 19 MiB more. internal/native/encoder_params.go reports it to clients.
#define VIDEO_CAPTURE_MAX_BYTES (8u << 20)

// A picture of the screen for an approval request (D20): the capture loop
// copies the next frame it dequeues, scaled down, while the caller waits.
// Only between DQBUF and QBUF does the buffer hold that frame alone.
typedef struct
{
    uint8_t *out;
    int cap, max_w, max_h;
    int w, h, result;
    bool done;
} grab_req_t;

static pthread_mutex_t grab_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t grab_cond;
static grab_req_t *grab_req = NULL;

// grab_scale samples a YUYV frame down to dw x dh YUYV, each sample the mean
// of a 2x2 block (chroma: of the two rows), centred in its source area.
static void grab_scale(const uint8_t *src, uint32_t sw, uint32_t sh, uint32_t stride, uint8_t *dst, int dw, int dh)
{
    for (int y = 0; y < dh; y++)
    {
        const uint32_t sy = (uint32_t)(((uint64_t)(2 * y + 1) * sh) / (2u * dh));
        const uint32_t sy1 = sy + 1 < sh ? sy + 1 : sy;
        const uint8_t *r0 = src + (size_t)sy * stride, *r1 = src + (size_t)sy1 * stride;
        uint8_t *out = dst + (size_t)y * dw * 2;
        for (int x = 0; x < dw; x += 2)
        {
            int ys[2];
            uint32_t first = 0;
            for (int k = 0; k < 2; k++)
            {
                // Even, so the pixel and the next share a macro-pixel.
                const uint32_t sx = (uint32_t)(((uint64_t)(2 * (x + k) + 1) * sw) / (2u * dw)) & ~1u;
                const uint32_t o = sx * 2;
                ys[k] = (r0[o] + r0[o + 2] + r1[o] + r1[o + 2] + 2) / 4;
                if (k == 0)
                    first = o;
            }
            out[x * 2] = (uint8_t)ys[0];
            out[x * 2 + 1] = (uint8_t)((r0[first + 1] + r1[first + 1] + 1) / 2);
            out[x * 2 + 2] = (uint8_t)ys[1];
            out[x * 2 + 3] = (uint8_t)((r0[first + 3] + r1[first + 3] + 1) / 2);
        }
    }
}

// grab_serve answers a waiting grab from the frame just dequeued (fd, a
// dma-buf of len bytes). Called from the capture loop only.
static void grab_serve(int fd, size_t len, uint32_t width, uint32_t height, uint32_t stride)
{
    pthread_mutex_lock(&grab_mutex);
    grab_req_t *r = grab_req;
    if (r == NULL || r->done)
    {
        pthread_mutex_unlock(&grab_mutex);
        return;
    }
    const RK_U64 t0 = get_us();
    int dw = (int)width < r->max_w ? (int)width : r->max_w;
    dw &= ~1;
    int dh = (int)((uint64_t)height * dw / width);
    if (dh > r->max_h)
    {
        dh = r->max_h;
        dw = (int)((uint64_t)width * dh / height) & ~1;
    }
    r->result = -1;
    if (dw >= 2 && dh >= 2 && (size_t)dw * dh * 2 <= (size_t)r->cap && (size_t)stride * height <= len)
    {
        void *p = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED)
        {
            struct dma_buf_sync sync = {.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ};
            ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
            grab_scale(p, width, height, stride, r->out, dw, dh);
            sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
            ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
            munmap(p, len);
            r->w = dw;
            r->h = dh;
            r->result = 0;
        }
        else
        {
            log_error("grab: mmap failed: %s", strerror(errno));
        }
    }
    r->done = true;
    log_info("grab: %dx%d from %ux%u in %llu us", dw, dh, width, height, (unsigned long long)(get_us() - t0));
    pthread_cond_broadcast(&grab_cond);
    pthread_mutex_unlock(&grab_mutex);
}

int video_grab_frame(uint8_t *out, int cap, int max_w, int max_h, int timeout_ms, int *w, int *h)
{
    grab_req_t r = {.out = out, .cap = cap, .max_w = max_w, .max_h = max_h, .result = -1};
    struct timespec until;
    clock_gettime(CLOCK_MONOTONIC, &until);
    until.tv_sec += timeout_ms / 1000;
    until.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L)
    {
        until.tv_sec++;
        until.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&grab_mutex);
    if (grab_req != NULL)
    {
        pthread_mutex_unlock(&grab_mutex);
        return -2; // one at a time
    }
    grab_req = &r;
    while (!r.done)
    {
        if (pthread_cond_timedwait(&grab_cond, &grab_mutex, &until) != 0)
            break;
    }
    grab_req = NULL;
    pthread_mutex_unlock(&grab_mutex);
    if (!r.done)
        return -3; // no frame came: not streaming, or no signal
    *w = r.w;
    *h = r.h;
    return r.result;
}

// The size of one capture buffer in the pool. A frame that needs more is not
// captured: a request to the pool for a larger block does not return. The
// fork's buffers hold 8 MiB (D10), not upstream's 1920 * 1080 * 3.
const uint32_t input_buffer_size = VIDEO_CAPTURE_MAX_BYTES;

static int32_t buf_init()
{
    MB_POOL_CONFIG_S stMbPoolCfg;
    memset(&stMbPoolCfg, 0, sizeof(MB_POOL_CONFIG_S));
    stMbPoolCfg.u64MBSize = input_buffer_size;
    stMbPoolCfg.u32MBCnt = input_buffer_count;
    stMbPoolCfg.enAllocType = MB_ALLOC_TYPE_DMA;
    stMbPoolCfg.bPreAlloc = RK_TRUE;
    memPool = RK_MPI_MB_CreatePool(&stMbPoolCfg);
    if (memPool == MB_INVALID_POOLID)
    {
        return -1;
    }
    log_info("created memory pool");

    return RK_SUCCESS;
}

#define SNAPSHOT_VENC_CHANNEL 1
#define SNAPSHOT_MIN_SIZE 16
#define SNAPSHOT_JPEG_QUALITY 80
#define SNAPSHOT_FINGERPRINT_ROW_STEP 4
#define SNAPSHOT_INVERSE_SHIFT 24

typedef struct
{
    uint8_t *pixels;
    size_t capacity;
    uint32_t width;
    uint32_t height;
    VIDEO_FRAME_INFO_S frame;
} snapshot_copy_t;

static pthread_mutex_t snapshot_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t snapshot_encode_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t snapshot_cond;
static snapshot_copy_t *snapshot_copy = NULL;
static uint8_t *snapshot_pixels = NULL;
static bool snapshot_stream_active = false;
static pthread_once_t snapshot_once = PTHREAD_ONCE_INIT;
static const jetkvm_video_snapshot_request_t *snapshot_request = NULL;
static jetkvm_video_snapshot_result_t *snapshot_result = NULL;
static int snapshot_status = 0;
static bool snapshot_done = false;
static uint8_t snapshot_full_luma[256];
static uint8_t snapshot_full_chroma[256];
static uint32_t snapshot_channel_width = 0;
static uint32_t snapshot_channel_height = 0;

static void snapshot_init(void)
{
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&snapshot_cond, &attr);
    pthread_condattr_destroy(&attr);

    for (int i = 0; i < 256; i++)
    {
        int luma = ((i - 16) * 255 + 109) / 219;
        int chroma = ((i - 128) * 255) / 224 + 128;
        snapshot_full_luma[i] = luma < 0 || i < 16 ? 0 : luma > 255 ? 255 : luma;
        snapshot_full_chroma[i] = chroma < 0 ? 0 : chroma > 255 ? 255 : chroma;
    }
}

static uint64_t snapshot_fingerprint(const uint8_t *src, uint32_t stride, uint32_t width, uint32_t height)
{
    uint64_t hash = 0xcbf29ce484222325ULL;
    for (uint32_t y = 0; y < height; y += SNAPSHOT_FINGERPRINT_ROW_STEP)
    {
        const uint8_t *row = src + (size_t)y * stride;
        for (uint32_t x = 0; x + 8 <= width * 2; x += 8)
        {
            uint64_t word;
            memcpy(&word, row + x, 8);
            hash = (hash ^ word) * 0x9e3779b97f4a7c15ULL;
        }
    }
    return hash;
}

static bool snapshot_scale(const uint8_t *src, uint32_t in_w, uint32_t in_h,
                           uint8_t *dst, uint32_t dst_stride, uint32_t out_w, uint32_t out_h,
                           uint32_t vir_w, uint32_t vir_h)
{
    uint32_t src_stride = in_w * 2;
    uint32_t half = in_w / 2, pairs = out_w / 2;
    uint32_t max_count = (in_w / out_w + 2) * (in_h / out_h + 1);
    size_t words = (size_t)in_w + 1 + 2 * ((size_t)half + 1) + max_count + 1;
    uint32_t *work = malloc(words * sizeof(uint32_t) + ((size_t)out_w + 1 + (size_t)in_w * 2) * sizeof(uint16_t));
    if (work == NULL)
        return false;
    uint32_t *luma = work, *cb = luma + in_w + 1, *cr = cb + half + 1, *inverse = cr + half + 1;
    uint16_t *span = (uint16_t *)(inverse + max_count + 1), *sum = span + out_w + 1;

    inverse[0] = 0;
    for (uint32_t n = 1; n <= max_count; n++)
        inverse[n] = ((1u << SNAPSHOT_INVERSE_SHIFT) + n - 1) / n;
    for (uint32_t i = 0; i <= out_w; i++)
        span[i] = (uint16_t)(i * in_w / out_w);
    luma[0] = cb[0] = cr[0] = 0;

    for (uint32_t oy = 0; oy < out_h; oy++)
    {
        uint32_t y0 = oy * in_h / out_h;
        uint32_t rows = (oy + 1) * in_h / out_h - y0;
        const uint8_t *row = src + (size_t)y0 * src_stride;
        for (uint32_t x = 0; x < src_stride; x++)
            sum[x] = row[x];
        for (uint32_t y = 1; y < rows; y++)
        {
            row += src_stride;
            for (uint32_t x = 0; x < src_stride; x++)
                sum[x] += row[x];
        }
        for (uint32_t q = 0; q < half; q++)
        {
            luma[2 * q + 1] = luma[2 * q] + sum[4 * q];
            cb[q + 1] = cb[q] + sum[4 * q + 1];
            luma[2 * q + 2] = luma[2 * q + 1] + sum[4 * q + 2];
            cr[q + 1] = cr[q] + sum[4 * q + 3];
        }

        uint8_t *out = dst + (size_t)oy * dst_stride;
        for (uint32_t p = 0; p < pairs; p++)
        {
            uint32_t xa = span[2 * p], xb = span[2 * p + 1], xc = span[2 * p + 2];
            uint32_t pa = xa / 2, pb = (xc + 1) / 2;
            uint32_t chroma = inverse[(pb - pa) * rows];
            out[0] = snapshot_full_luma[(luma[xb] - luma[xa]) * inverse[(xb - xa) * rows] >> SNAPSHOT_INVERSE_SHIFT];
            out[1] = snapshot_full_chroma[(cb[pb] - cb[pa]) * chroma >> SNAPSHOT_INVERSE_SHIFT];
            out[2] = snapshot_full_luma[(luma[xc] - luma[xb]) * inverse[(xc - xb) * rows] >> SNAPSHOT_INVERSE_SHIFT];
            out[3] = snapshot_full_chroma[(cr[pb] - cr[pa]) * chroma >> SNAPSHOT_INVERSE_SHIFT];
            out += 4;
        }
        for (uint32_t x = out_w; x < vir_w; x += 2)
        {
            memcpy(out, out - 4, 4);
            out += 4;
        }
    }
    for (uint32_t y = out_h; y < vir_h; y++)
        memcpy(dst + (size_t)y * dst_stride, dst + (size_t)(out_h - 1) * dst_stride, dst_stride);
    free(work);
    return true;
}

static void snapshot_close_channel(void)
{
    if (snapshot_channel_width == 0)
        return;
    RK_MPI_VENC_DestroyChn(SNAPSHOT_VENC_CHANNEL);
    snapshot_channel_width = 0;
    snapshot_channel_height = 0;
}

static int snapshot_encode(const jetkvm_video_snapshot_request_t *req, jetkvm_video_snapshot_result_t *res,
                           const VIDEO_FRAME_INFO_S *source, MB_BLK blk, uint32_t out_w, uint32_t out_h,
                           uint32_t vir_w, uint32_t vir_h)
{
    RK_S32 ret;
    if (snapshot_channel_width != out_w || snapshot_channel_height != out_h)
    {
        snapshot_close_channel();

        VENC_CHN_ATTR_S attr;
        memset(&attr, 0, sizeof(attr));
        attr.stVencAttr.enType = RK_VIDEO_ID_JPEG;
        attr.stVencAttr.enPixelFormat = RK_FMT_YUV422_YUYV;
        attr.stVencAttr.u32PicWidth = out_w;
        attr.stVencAttr.u32PicHeight = out_h;
        attr.stVencAttr.u32VirWidth = vir_w;
        attr.stVencAttr.u32VirHeight = vir_h;
        attr.stVencAttr.u32StreamBufCnt = 1;
        attr.stVencAttr.u32BufSize = JETKVM_VIDEO_SNAPSHOT_MAX_BYTES;
        attr.stVencAttr.enMirror = MIRROR_NONE;
        attr.stVencAttr.stAttrJpege.enReceiveMode = VENC_PIC_RECEIVE_SINGLE;

        ret = RK_MPI_VENC_CreateChn(SNAPSHOT_VENC_CHANNEL, &attr);
        if (ret != RK_SUCCESS)
        {
            log_error("snapshot: RK_MPI_VENC_CreateChn failed: %#x", ret);
            return JETKVM_VIDEO_SNAPSHOT_FAILED;
        }
        snapshot_channel_width = out_w;
        snapshot_channel_height = out_h;

        VENC_JPEG_PARAM_S jpeg;
        memset(&jpeg, 0, sizeof(jpeg));
        ret = RK_MPI_VENC_GetJpegParam(SNAPSHOT_VENC_CHANNEL, &jpeg);
        if (ret == RK_SUCCESS)
        {
            jpeg.u32Qfactor = SNAPSHOT_JPEG_QUALITY;
            ret = RK_MPI_VENC_SetJpegParam(SNAPSHOT_VENC_CHANNEL, &jpeg);
        }
        if (ret != RK_SUCCESS)
            log_warn("snapshot: setting the JPEG quality failed: %#x", ret);
    }

    int status = JETKVM_VIDEO_SNAPSHOT_FAILED;
    bool receiving = false;

    VENC_RECV_PIC_PARAM_S recv;
    memset(&recv, 0, sizeof(recv));
    recv.s32RecvPicNum = 1;
    ret = RK_MPI_VENC_StartRecvFrame(SNAPSHOT_VENC_CHANNEL, &recv);
    if (ret != RK_SUCCESS)
    {
        log_error("snapshot: RK_MPI_VENC_StartRecvFrame failed: %#x", ret);
        goto done;
    }
    receiving = true;

    VIDEO_FRAME_INFO_S frame = *source;
    frame.stVFrame.u32Width = out_w;
    frame.stVFrame.u32Height = out_h;
    frame.stVFrame.u32VirWidth = vir_w;
    frame.stVFrame.u32VirHeight = vir_h;
    frame.stVFrame.pMbBlk = blk;
    ret = RK_MPI_VENC_SendFrame(SNAPSHOT_VENC_CHANNEL, &frame, 1000);
    if (ret != RK_SUCCESS)
    {
        log_error("snapshot: RK_MPI_VENC_SendFrame failed: %#x", ret);
        goto done;
    }

    VENC_PACK_S pack;
    VENC_STREAM_S stream;
    memset(&pack, 0, sizeof(pack));
    memset(&stream, 0, sizeof(stream));
    stream.pstPack = &pack;
    ret = RK_MPI_VENC_GetStream(SNAPSHOT_VENC_CHANNEL, &stream, 1000);
    if (ret != RK_SUCCESS)
    {
        log_error("snapshot: RK_MPI_VENC_GetStream failed: %#x", ret);
        goto done;
    }
    void *data = RK_MPI_MB_Handle2VirAddr(pack.pMbBlk);
    if (data != NULL && pack.u32Len <= JETKVM_VIDEO_SNAPSHOT_MAX_BYTES)
    {
        memcpy(req->out, data, pack.u32Len);
        res->len = pack.u32Len;
        status = JETKVM_VIDEO_SNAPSHOT_OK;
    }
    else
    {
        log_error("snapshot: the JPEG of %u bytes does not fit", pack.u32Len);
    }
    RK_MPI_VENC_ReleaseStream(SNAPSHOT_VENC_CHANNEL, &stream);

done:
    if (receiving)
        RK_MPI_VENC_StopRecvFrame(SNAPSHOT_VENC_CHANNEL);
    if (status != JETKVM_VIDEO_SNAPSHOT_OK)
        snapshot_close_channel();
    return status;
}

static int snapshot_take(int fd, const VIDEO_FRAME_INFO_S *source, uint32_t width, uint32_t height)
{
    const jetkvm_video_snapshot_request_t *req = snapshot_request;
    jetkvm_video_snapshot_result_t *res = snapshot_result;
    snapshot_copy_t *copy = snapshot_copy;

    const uint8_t *src = RK_MPI_MB_Handle2VirAddr(source->stVFrame.pMbBlk);
    if (src == NULL)
        return JETKVM_VIDEO_SNAPSHOT_FAILED;
    uint32_t src_stride = (capture_stride_px >= width ? capture_stride_px : width) * 2;

    uint32_t even_width = width & ~1u;
    uint32_t crop_x = 0, crop_y = 0, crop_w = even_width, crop_h = height;
    if (req->crop_width != 0 && req->crop_height != 0)
    {
        if (req->crop_x >= width || req->crop_width > width - req->crop_x ||
            req->crop_y >= height || req->crop_height > height - req->crop_y)
            return JETKVM_VIDEO_SNAPSHOT_BAD_REGION;
        uint32_t right = (req->crop_x + req->crop_width + 1) & ~1u;
        crop_x = req->crop_x & ~1u;
        crop_y = req->crop_y;
        crop_w = (right > even_width ? even_width : right) - crop_x;
        crop_h = req->crop_height;
    }

    uint32_t out_w = crop_w, out_h = crop_h;
    if (out_w > JETKVM_VIDEO_SNAPSHOT_MAX_WIDTH)
    {
        out_h = out_h * JETKVM_VIDEO_SNAPSHOT_MAX_WIDTH / out_w;
        out_w = JETKVM_VIDEO_SNAPSHOT_MAX_WIDTH;
    }
    if (out_h > JETKVM_VIDEO_SNAPSHOT_MAX_HEIGHT)
    {
        out_w = out_w * JETKVM_VIDEO_SNAPSHOT_MAX_HEIGHT / out_h;
        out_h = JETKVM_VIDEO_SNAPSHOT_MAX_HEIGHT;
    }
    out_w &= ~1u;
    out_h &= ~1u;
    if (out_w < SNAPSHOT_MIN_SIZE || out_h < SNAPSHOT_MIN_SIZE)
        return JETKVM_VIDEO_SNAPSHOT_BAD_REGION;

    size_t row_bytes = (size_t)crop_w * 2;
    if (!req->fingerprint_only && (copy == NULL || row_bytes * crop_h > copy->capacity))
        return JETKVM_VIDEO_SNAPSHOT_FAILED;

    res->len = 0;
    res->fingerprint = 0;
    res->source_width = width;
    res->source_height = height;
    res->width = out_w;
    res->height = out_h;

    struct dma_buf_sync sync = {.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ};
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);

    if (req->fingerprint_only)
    {
        res->fingerprint = snapshot_fingerprint(src, src_stride, width, height);
    }
    else
    {
        const uint8_t *row = src + (size_t)crop_y * src_stride + (size_t)crop_x * 2;
        uint8_t *out = copy->pixels;
        for (uint32_t y = 0; y < crop_h; y++, row += src_stride, out += row_bytes)
            memcpy(out, row, row_bytes);
        copy->width = crop_w;
        copy->height = crop_h;
        copy->frame = *source;
    }

    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
    return JETKVM_VIDEO_SNAPSHOT_OK;
}

static int snapshot_finish(const jetkvm_video_snapshot_request_t *req, jetkvm_video_snapshot_result_t *res,
                           const snapshot_copy_t *copy)
{
    uint32_t out_w = res->width, out_h = res->height;
    uint32_t vir_w = RK_ALIGN_16(out_w), vir_h = RK_ALIGN_16(out_h);

    int status = JETKVM_VIDEO_SNAPSHOT_FAILED;
    MB_BLK blk = RK_NULL;
    if (RK_MPI_SYS_MmzAlloc_Cached(&blk, RK_NULL, RK_NULL, vir_w * 2 * vir_h) != RK_SUCCESS)
    {
        log_error("snapshot: no memory for a %ux%u frame", vir_w, vir_h);
        return status;
    }
    if (snapshot_scale(copy->pixels, copy->width, copy->height, RK_MPI_MB_Handle2VirAddr(blk), vir_w * 2, out_w, out_h, vir_w, vir_h))
    {
        RK_MPI_SYS_MmzFlushCache(blk, RK_FALSE);
        status = snapshot_encode(req, res, &copy->frame, blk, out_w, out_h, vir_w, vir_h);
    }
    else
    {
        log_error("snapshot: no memory to scale a %ux%u frame", copy->width, copy->height);
    }
    RK_MPI_SYS_Free(blk);
    if (!snapshot_stream_active)
        snapshot_close_channel();
    return status;
}

static void snapshot_serve(int fd, const VIDEO_FRAME_INFO_S *source, uint32_t width, uint32_t height)
{
    pthread_mutex_lock(&snapshot_mutex);
    if (snapshot_request != NULL && !snapshot_done)
    {
        snapshot_status = snapshot_take(fd, source, width, height);
        snapshot_done = true;
        pthread_cond_signal(&snapshot_cond);
    }
    pthread_mutex_unlock(&snapshot_mutex);
}

int video_snapshot(const jetkvm_video_snapshot_request_t *request, jetkvm_video_snapshot_result_t *result)
{
    pthread_once(&snapshot_once, snapshot_init);

    snapshot_copy_t copy;
    memset(&copy, 0, sizeof(copy));
    if (!request->fingerprint_only)
    {
        if (snapshot_pixels == NULL)
        {
            snapshot_pixels = malloc(input_buffer_size);
            if (snapshot_pixels == NULL)
            {
                log_error("snapshot: no memory for a copy of %u bytes", input_buffer_size);
                return JETKVM_VIDEO_SNAPSHOT_FAILED;
            }
            memset(snapshot_pixels, 0, input_buffer_size);
        }
        copy.pixels = snapshot_pixels;
        copy.capacity = input_buffer_size;
    }

    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += request->timeout_ms / 1000;
    deadline.tv_nsec += (long)(request->timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L)
    {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    pthread_mutex_lock(&snapshot_mutex);
    snapshot_request = request;
    snapshot_result = result;
    snapshot_copy = copy.pixels != NULL ? &copy : NULL;
    snapshot_done = false;
    int rc = 0;
    while (!snapshot_done && rc == 0)
    {
        rc = pthread_cond_timedwait(&snapshot_cond, &snapshot_mutex, &deadline);
    }
    int status = snapshot_done ? snapshot_status : JETKVM_VIDEO_SNAPSHOT_NO_FRAME;
    snapshot_request = NULL;
    snapshot_result = NULL;
    snapshot_copy = NULL;
    pthread_mutex_unlock(&snapshot_mutex);

    if (status == JETKVM_VIDEO_SNAPSHOT_OK && !request->fingerprint_only)
    {
        pthread_mutex_lock(&snapshot_encode_mutex);
        status = snapshot_finish(request, result, &copy);
        pthread_mutex_unlock(&snapshot_encode_mutex);
    }
    return status;
}

#define JPEG_STREAM_VENC_CHANNEL 2
#define JPEG_STREAM_CHANGE_MARGIN 8
#define JPEG_STREAM_REFRESH_US 1000000
#define JPEG_STREAM_PACING_SLACK_US 4000
#define JPEG_STREAM_STUCK_US 1000000
#define JPEG_STREAM_RETRY_US 1000000
#define JPEG_STREAM_MIN_FPS 1
#define JPEG_STREAM_MAX_FPS 60
#define JPEG_STREAM_MIN_QUALITY 10
#define JPEG_STREAM_MAX_QUALITY 95
#define JPEG_LUMA_RANGE 219
#define JPEG_CHROMA_RANGE 224

static const uint8_t jpeg_base_luma[64] = {
    16, 11, 10, 16, 24, 40, 51, 61,
    12, 12, 14, 19, 26, 58, 60, 55,
    14, 13, 16, 24, 40, 57, 69, 56,
    14, 17, 22, 29, 51, 87, 80, 62,
    18, 22, 37, 56, 68, 109, 103, 77,
    24, 35, 55, 64, 81, 104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101,
    72, 92, 95, 98, 112, 100, 103, 99};

static const uint8_t jpeg_base_chroma[64] = {
    17, 18, 24, 47, 99, 99, 99, 99,
    18, 21, 26, 66, 99, 99, 99, 99,
    24, 26, 56, 99, 99, 99, 99, 99,
    47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99};

static pthread_mutex_t jpeg_stream_mutex = PTHREAD_MUTEX_INITIALIZER;
static bool jpeg_stream_wanted = false;
static uint32_t jpeg_stream_wanted_fps = 0;
static uint32_t jpeg_stream_wanted_quality = 0;

static bool jpeg_stream_open = false;
static uint32_t jpeg_stream_quality = 0;
static uint32_t jpeg_stream_width = 0;
static uint32_t jpeg_stream_height = 0;
static uint64_t jpeg_stream_sent_us = 0;
static uint64_t jpeg_stream_next_us = 0;
static uint32_t jpeg_stream_paced_fps = 0;
static uint64_t jpeg_stream_retry_us = 0;
static uint64_t jpeg_stream_quality_retry_us = 0;
static pthread_t jpeg_stream_thread;
static atomic_bool jpeg_stream_running = false;
static atomic_bool jpeg_stream_dirty = false;
static atomic_int jpeg_stream_inflight = 0;

static uint32_t jpeg_full_range(uint32_t value, uint32_t range)
{
    uint32_t full = (value * 255 + range / 2) / range;
    return full > 255 ? 255 : full;
}

static uint8_t jpeg_range_step(uint32_t value, uint32_t range)
{
    for (; value < range; value++)
    {
        int32_t error = (int32_t)(jpeg_full_range(value, range) * range) - (int32_t)(value * 255);
        if (error < 0)
            error = -error;
        if ((uint32_t)error * 64 <= value * 255)
            break;
    }
    return value > range ? range : value;
}

static void jpeg_quantization_table(uint8_t *table, const uint8_t *base, uint32_t quality, uint32_t range)
{
    uint32_t scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
    for (int i = 0; i < 64; i++)
    {
        uint32_t value = (base[i] * scale + 50) / 100;
        table[i] = jpeg_range_step(value < 1 ? 1 : value, range);
    }
}

static void jpeg_expand_range(uint8_t *jpeg, uint32_t len)
{
    uint32_t pos = 2;
    while (pos + 4 <= len && jpeg[pos] == 0xFF && jpeg[pos + 1] != 0xDA)
    {
        uint32_t segment = ((uint32_t)jpeg[pos + 2] << 8) | jpeg[pos + 3];
        uint32_t end = pos + 2 + segment;
        if (segment < 2 || end > len)
            return;
        if (jpeg[pos + 1] == 0xDB)
        {
            uint32_t p = pos + 4;
            while (p + 65 <= end && (jpeg[p] >> 4) == 0)
            {
                uint32_t range = (jpeg[p] & 0x0F) == 0 ? JPEG_LUMA_RANGE : JPEG_CHROMA_RANGE;
                for (uint32_t i = 1; i <= 64; i++)
                    jpeg[p + i] = jpeg_full_range(jpeg[p + i], range);
                p += 65;
            }
        }
        pos = end;
    }
}

static void *jpeg_stream_read(void *arg)
{
    (void)arg;
    VENC_PACK_S pack;
    VENC_STREAM_S stream;
    while (jpeg_stream_running)
    {
        memset(&pack, 0, sizeof(pack));
        memset(&stream, 0, sizeof(stream));
        stream.pstPack = &pack;
        RK_S32 ret = RK_MPI_VENC_GetStream(JPEG_STREAM_VENC_CHANNEL, &stream, 200);
        if (ret == RK_ERR_VENC_BUF_EMPTY)
            continue;
        if (ret != RK_SUCCESS)
        {
            log_error("jpeg stream: RK_MPI_VENC_GetStream failed: %#x", ret);
            atomic_store(&jpeg_stream_inflight, 0);
            usleep(100000);
            continue;
        }
        uint8_t *data = RK_MPI_MB_Handle2VirAddr(pack.pMbBlk);
        if (data != NULL && pack.u32Len > 4)
        {
            jpeg_expand_range(data, pack.u32Len);
            if (video_ring_active())
            {
                video_ring_send_jpeg(data, (size_t)pack.u32Len, pack.u64PTS,
                                     (uint16_t)jpeg_stream_width, (uint16_t)jpeg_stream_height);
            }
            else
            {
                video_send_jpeg(data, (ssize_t)pack.u32Len, pack.u64PTS);
            }
        }
        RK_MPI_VENC_ReleaseStream(JPEG_STREAM_VENC_CHANNEL, &stream);
        int prev = atomic_fetch_sub(&jpeg_stream_inflight, 1);
        if (prev <= 0)
            atomic_store(&jpeg_stream_inflight, 0);
    }
    return NULL;
}

static void jpeg_stream_close(void)
{
    if (!jpeg_stream_open)
        return;
    jpeg_stream_running = false;
    pthread_join(jpeg_stream_thread, NULL);
    RK_MPI_VENC_StopRecvFrame(JPEG_STREAM_VENC_CHANNEL);
    RK_MPI_VENC_DestroyChn(JPEG_STREAM_VENC_CHANNEL);
    jpeg_stream_open = false;
    atomic_store(&jpeg_stream_inflight, 0);
    jpeg_stream_next_us = 0;
    log_info("jpeg stream: closed");
}

static bool jpeg_stream_set_quality(uint32_t quality)
{
    VENC_JPEG_PARAM_S jpeg;
    memset(&jpeg, 0, sizeof(jpeg));
    RK_S32 ret = RK_MPI_VENC_GetJpegParam(JPEG_STREAM_VENC_CHANNEL, &jpeg);
    if (ret == RK_SUCCESS)
    {
        jpeg.u32Qfactor = 0;
        jpeg_quantization_table(jpeg.u8YQt, jpeg_base_luma, quality, JPEG_LUMA_RANGE);
        jpeg_quantization_table(jpeg.u8CbQt, jpeg_base_chroma, quality, JPEG_CHROMA_RANGE);
        memcpy(jpeg.u8CrQt, jpeg.u8CbQt, sizeof(jpeg.u8CrQt));
        ret = RK_MPI_VENC_SetJpegParam(JPEG_STREAM_VENC_CHANNEL, &jpeg);
    }
    if (ret != RK_SUCCESS)
    {
        log_warn("jpeg stream: setting the quantization tables failed: %#x", ret);
        return false;
    }
    jpeg_stream_quality = quality;
    return true;
}

static bool jpeg_stream_start(uint32_t width, uint32_t height, uint32_t quality)
{
    VENC_CHN_ATTR_S attr;
    memset(&attr, 0, sizeof(attr));
    attr.stVencAttr.enType = RK_VIDEO_ID_JPEG;
    attr.stVencAttr.enPixelFormat = RK_FMT_YUV422_YUYV;
    attr.stVencAttr.u32PicWidth = width;
    attr.stVencAttr.u32PicHeight = height;
    attr.stVencAttr.u32VirWidth = venc_vir_width(width);
    attr.stVencAttr.u32VirHeight = RK_ALIGN_16(height);
    attr.stVencAttr.u32StreamBufCnt = 2;
    attr.stVencAttr.u32BufSize = JETKVM_VIDEO_JPEG_MAX_BYTES;
    attr.stVencAttr.enMirror = MIRROR_NONE;
    attr.stVencAttr.stAttrJpege.enReceiveMode = VENC_PIC_RECEIVE_MULTI;

    RK_S32 ret = RK_MPI_VENC_CreateChn(JPEG_STREAM_VENC_CHANNEL, &attr);
    if (ret != RK_SUCCESS)
    {
        log_error("jpeg stream: RK_MPI_VENC_CreateChn failed: %#x", ret);
        return false;
    }

    jpeg_stream_quality = 0;
    jpeg_stream_quality_retry_us = 0;
    jpeg_stream_set_quality(quality);

    VENC_RECV_PIC_PARAM_S recv;
    memset(&recv, 0, sizeof(recv));
    recv.s32RecvPicNum = -1;
    ret = RK_MPI_VENC_StartRecvFrame(JPEG_STREAM_VENC_CHANNEL, &recv);
    if (ret != RK_SUCCESS)
    {
        log_error("jpeg stream: RK_MPI_VENC_StartRecvFrame failed: %#x", ret);
        RK_MPI_VENC_DestroyChn(JPEG_STREAM_VENC_CHANNEL);
        return false;
    }

    jpeg_stream_open = true;
    jpeg_stream_width = width;
    jpeg_stream_height = height;
    jpeg_stream_sent_us = 0;
    jpeg_stream_next_us = 0;
    atomic_store(&jpeg_stream_inflight, 0);
    jpeg_stream_dirty = true;

    jpeg_stream_running = true;
    if (pthread_create(&jpeg_stream_thread, NULL, jpeg_stream_read, NULL) != 0)
    {
        log_error("jpeg stream: failed to start the reader thread");
        jpeg_stream_running = false;
        jpeg_stream_open = false;
        RK_MPI_VENC_StopRecvFrame(JPEG_STREAM_VENC_CHANNEL);
        RK_MPI_VENC_DestroyChn(JPEG_STREAM_VENC_CHANNEL);
        return false;
    }
    log_info("jpeg stream: started at %ux%u, quality %u", width, height, quality);
    return true;
}

static void jpeg_stream_serve(const VIDEO_FRAME_INFO_S *frame, uint32_t width, uint32_t height)
{
    pthread_mutex_lock(&jpeg_stream_mutex);
    bool wanted = jpeg_stream_wanted;
    uint32_t fps = jpeg_stream_wanted_fps;
    uint32_t quality = jpeg_stream_wanted_quality;
    pthread_mutex_unlock(&jpeg_stream_mutex);

    if (jpeg_stream_open && (!wanted || width != jpeg_stream_width || height != jpeg_stream_height))
        jpeg_stream_close();
    if (!wanted)
        return;

    uint64_t now = frame->stVFrame.u64PTS;
    if (!jpeg_stream_open)
    {
        if (now < jpeg_stream_retry_us)
            return;
        if (!jpeg_stream_start(width, height, quality))
        {
            jpeg_stream_retry_us = now + JPEG_STREAM_RETRY_US;
            return;
        }
    }
    int inflight = atomic_load(&jpeg_stream_inflight);
    if (inflight >= 2)
    {
        if (now - jpeg_stream_sent_us < JPEG_STREAM_STUCK_US)
            return;
        log_warn("jpeg stream: no picture from the encoder for %llu ms", (now - jpeg_stream_sent_us) / 1000);
        atomic_store(&jpeg_stream_inflight, 0);
        jpeg_stream_dirty = true;
    }
    if (quality != jpeg_stream_quality && now >= jpeg_stream_quality_retry_us)
    {
        if (jpeg_stream_set_quality(quality))
            jpeg_stream_dirty = true;
        else
            jpeg_stream_quality_retry_us = now + JPEG_STREAM_RETRY_US;
    }
    if (now - jpeg_stream_sent_us >= JPEG_STREAM_REFRESH_US)
        jpeg_stream_dirty = true;
    if (!jpeg_stream_dirty)
        return;

    uint64_t interval_us = 1000000u / fps;
    // A deadline from another rate is of no use: after 4 fps it can be 250 ms away.
    if (fps != jpeg_stream_paced_fps || jpeg_stream_next_us == 0 || now > jpeg_stream_next_us + interval_us * 2)
        jpeg_stream_next_us = now;
    jpeg_stream_paced_fps = fps;
    if (now + JPEG_STREAM_PACING_SLACK_US < jpeg_stream_next_us)
        return;

    jpeg_stream_dirty = false;
    atomic_fetch_add(&jpeg_stream_inflight, 1);
    jpeg_stream_sent_us = now;
    jpeg_stream_next_us += interval_us;
    RK_S32 ret = RK_MPI_VENC_SendFrame(JPEG_STREAM_VENC_CHANNEL, frame, 0);
    if (ret != RK_SUCCESS)
    {
        int prev = atomic_fetch_sub(&jpeg_stream_inflight, 1);
        if (prev <= 0)
            atomic_store(&jpeg_stream_inflight, 0);
        jpeg_stream_dirty = true;
    }
}

void video_set_jpeg_stream(bool enabled, uint32_t fps, uint32_t quality)
{
    if (fps < JPEG_STREAM_MIN_FPS)
        fps = JPEG_STREAM_MIN_FPS;
    if (fps > JPEG_STREAM_MAX_FPS)
        fps = JPEG_STREAM_MAX_FPS;
    if (quality < JPEG_STREAM_MIN_QUALITY)
        quality = JPEG_STREAM_MIN_QUALITY;
    if (quality > JPEG_STREAM_MAX_QUALITY)
        quality = JPEG_STREAM_MAX_QUALITY;

    pthread_mutex_lock(&jpeg_stream_mutex);
    if (enabled && !jpeg_stream_wanted)
        jpeg_stream_dirty = true;
    jpeg_stream_wanted = enabled;
    jpeg_stream_wanted_fps = fps;
    jpeg_stream_wanted_quality = quality;
    pthread_mutex_unlock(&jpeg_stream_mutex);
}

pthread_t *format_thread = NULL;

int video_init(float factor)
{
    stop_event_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    stall_event_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (stop_event_fd < 0 || stall_event_fd < 0)
    {
        log_error("failed to create the video events: %s", strerror(errno));
        return errno;
    }
    pthread_condattr_t cond_attr;
    pthread_condattr_init(&cond_attr);
    pthread_condattr_setclock(&cond_attr, CLOCK_MONOTONIC);
    pthread_cond_init(&venc_out_cond, &cond_attr);
    pthread_cond_init(&grab_cond, &cond_attr);
    pthread_condattr_destroy(&cond_attr);

    detect_sleep_mode();
    venc_params_load_env();

    if (factor <= 0) {
        factor = 1.0f;
    }
    quality_factor = factor;

    if (RK_MPI_SYS_Init() != RK_SUCCESS)
    {
        log_error("RK_MPI_SYS_Init failed");
        return RK_FAILURE;
    }

    if (sub_dev_fd < 0)
    {
        sub_dev_fd = open(SUB_DEV, O_RDWR);
        if (sub_dev_fd < 0)
        {
            log_error("failed to open control sub device %s: %s", SUB_DEV, strerror(errno));
            return errno;
        }
        log_info("opened control sub device %s", SUB_DEV);
    }

    int32_t ret = buf_init();
    if (ret != RK_SUCCESS)
    {
        log_error("buf_init failed with error: %d", ret);
        return ret;
    }
    log_info("buf_init completed successfully");

    format_thread = malloc(sizeof(pthread_t));
    pthread_create(format_thread, NULL, run_detect_format, NULL);
    return RK_SUCCESS;
}

// static int32_t venc_set_param(int32_t bitrate, int32_t max_bitrate, int32_t width, int32_t height)
// {

//     VENC_CHN_ATTR_S stAttr;
//     populate_venc_attr(&stAttr, bitrate, max_bitrate, width, height);
//     VENC_CHN_PARAM_S stParam;
//     memset(&stParam, 0, sizeof(VENC_CHN_PARAM_S));

//     RK_MPI_VENC_StopRecvFrame(VENC_CHANNEL);

//     int32_t ret = RK_MPI_VENC_SetChnParam(VENC_CHANNEL, &stAttr);
//     if (ret < 0)
//     {
//         RK_LOGE("error RK_MPI_VENC_SetChnParam, %d", ret);
//         return ret;
//     }
//     VENC_RECV_PIC_PARAM_S stRecvParam;
//     memset(&stRecvParam, 0, sizeof(VENC_RECV_PIC_PARAM_S));
//     stRecvParam.s32RecvPicNum = -1;
//     ret = RK_MPI_VENC_StartRecvFrame(VENC_CHANNEL, &stRecvParam);
//     if (ret < 0)
//     {
//         RK_LOGE("error RK_MPI_VENC_StartRecvFrame, %d", ret);
//         return ret;
//     }

//     return RK_SUCCESS;
// }

/**
 * @brief Continuously reads encoded video streams and sends them over unix socket.
 *
 * @param arg Unused parameter (void pointer for thread compatibility)
 * @return NULL Always returns NULL
 */
static void *venc_read_stream(void *arg)
{
    (void)arg;
    void *pData = RK_NULL;
    int loopCount = 0;
    int s32Ret;

    set_realtime_priority("encoder output");
    min_window_t encode_times_i = {0}, encode_times_p = {0};
    VENC_STREAM_S stFrame;
    stFrame.pstPack = malloc(sizeof(VENC_PACK_S));
    RK_U32 still_bytes = UINT32_MAX;
    while (venc_running)
    {
        log_trace("RK_MPI_VENC_GetStream");
        s32Ret = RK_MPI_VENC_GetStream(VENC_CHANNEL, &stFrame, 200); // blocks max 200ms
        if (s32Ret == RK_SUCCESS)
        {
            RK_U64 nowUs = get_us();
            RK_U64 sentUs = encode_sent_at(stFrame.pstPack->u64PTS);
            log_trace("chn:0, loopCount:%d enc->seq:%d wd:%d pts=%llu delay=%lldus",
                   loopCount, stFrame.u32Seq, stFrame.pstPack->u32Len,
                   stFrame.pstPack->u64PTS, nowUs - stFrame.pstPack->u64PTS);
            pData = RK_MPI_MB_Handle2VirAddr(stFrame.pstPack->pMbBlk);
            const size_t len = stFrame.pstPack->u32Len;
            const RK_U64 pts = stFrame.pstPack->u64PTS;
            const bool idr = venc_count_output(pData, len);
            atomic_fetch_sub(&encode_in_flight, 1);
            if (sentUs != 0)
            {
                min_window_t *times = idr ? &encode_times_i : &encode_times_p;
                min_window_add(times, nowUs - sentUs);
                if (idr || times->count >= ENCODE_LEAD_SETTLE_FRAMES)
                    atomic_store(idr ? &encode_min_i_us : &encode_min_p_us, min_window_get(times));
            }
            pace_note(nowUs, len);
            if (video_ring_active())
            {
                video_ring_send_video(pData, len, pts, venc_codec_type, (uint16_t)venc_width, (uint16_t)venc_height);
            }
            else
            {
                video_send_frame(pData, (ssize_t)len, pts, venc_codec_type);
            }
            if (tm_on())
            {
                RK_U64 handed = get_us();
                pthread_mutex_lock(&tm_mutex);
                tm_add(&tm_enc, (uint32_t)(nowUs - pts));
                tm_add(&tm_hand, (uint32_t)(handed - nowUs));
                tm_add(&tm_size, (uint32_t)len);
                tm_maybe_report();
                pthread_mutex_unlock(&tm_mutex);
            }
            RK_U32 bytes = stFrame.pstPack->u32Len;
            if (bytes < still_bytes)
                still_bytes = bytes;
            if (bytes > still_bytes + still_bytes / 8 + JPEG_STREAM_CHANGE_MARGIN)
                jpeg_stream_dirty = true;
            s32Ret = RK_MPI_VENC_ReleaseStream(VENC_CHANNEL, &stFrame);
            if (s32Ret != RK_SUCCESS)
            {
                log_error("RK_MPI_VENC_ReleaseStream fail %x", s32Ret);
            }
            still_on_frame(len, idr);
            loopCount++;
        }
        else
        {
            if (s32Ret == RK_ERR_VENC_BUF_EMPTY)
            {
                continue;
            }
            log_error("RK_MPI_VENC_GetStream fail %x", s32Ret);
            break;
        }
    }
    log_info("exiting venc_read_stream");
    free(stFrame.pstPack);
    return NULL;
}

uint32_t detected_width, detected_height;
// detected_fps is the rounded source vrefresh from the latest dv-timings query.
// 60 is a safe default until the first SOURCE_CHANGE event fires.
uint32_t detected_fps = 60;
bool detected_signal = false, streaming_flag = false;

bool streaming_stopped = true;
pthread_mutex_t streaming_stopped_mutex = PTHREAD_MUTEX_INITIALIZER;

pthread_t *streaming_thread = NULL;
pthread_mutex_t streaming_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t video_lifecycle_mutex = PTHREAD_MUTEX_INITIALIZER;

bool get_streaming_flag()
{
    log_info("getting streaming flag");
    pthread_mutex_lock(&streaming_mutex);
    bool flag = streaming_flag;
    pthread_mutex_unlock(&streaming_mutex);
    return flag;
}

void set_streaming_flag(bool flag)
{
    log_info("setting streaming flag to %d", flag);

    pthread_mutex_lock(&streaming_mutex);
    streaming_flag = flag;
    eventfd_t ignored;
    if (flag)
        eventfd_read(stop_event_fd, &ignored);
    else
        eventfd_write(stop_event_fd, 1);
    pthread_mutex_unlock(&streaming_mutex);

    video_send_format_report();
}

void set_streaming_stopped(bool stopped)
{
    pthread_mutex_lock(&streaming_stopped_mutex);
    streaming_stopped = stopped;
    pthread_mutex_unlock(&streaming_stopped_mutex);

    video_send_format_report();
}

bool get_streaming_stopped()
{
    pthread_mutex_lock(&streaming_stopped_mutex);
    bool stopped = streaming_stopped;
    pthread_mutex_unlock(&streaming_stopped_mutex);
    return stopped;
}

void write_buffer_to_file(const uint8_t *buffer, size_t length, const char *filename)
{
    FILE *file = fopen(filename, "wb");
    fwrite(buffer, 1, length, file);
    fclose(file);
}

static void *run_video_stream_body(void *arg);

// Whether a frame of the source's fps goes to the encoder: frames are dropped
// evenly to encode_fps (D06), and one that is due while the pacing bucket is
// full (D18) is left out and spends its turn too, so no burst follows. Done
// here rather than via the VENC dst frame rate, whose drop behaviour rockit
// does not document. Called once for each captured frame.
static bool frame_due(uint32_t *credit, uint32_t fps, RK_U64 now_us)
{
    *credit += venc_live.encode_fps;
    if (*credit < fps)
        return false;
    *credit -= fps;
    return pace_allows(now_us);
}

// release_capture_buffers gives back the memory blocks a capture setup took.
// The pool holds only input_buffer_count blocks, so a setup that fails without
// it leaves every later start unable to get them.
static void release_capture_buffers(struct buffer *buffers)
{
    for (int i = 0; i < input_buffer_count; i++)
    {
        if (buffers[i].mb_blk != NULL)
        {
            RK_MPI_MB_ReleaseMB(buffers[i].mb_blk);
            buffers[i].mb_blk = NULL;
        }
    }
}

// run_video_stream marks the stream stopped on every exit of its body, the
// early error returns included, so a later start can reap the thread.
void *run_video_stream(void *arg)
{
    void *result = run_video_stream_body(arg);
    set_streaming_stopped(true);
    return result;
}

static void *run_video_stream_body(void *arg)
{
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;

    log_info("running video stream");

    set_streaming_stopped(false);
    unsigned waits_without_signal = 0;
    while (streaming_flag)
    {
        if (detected_signal == false)
        {
            usleep(10000); // Reduced to 10ms for better responsiveness to streaming_flag changes
            if (waits_without_signal++ % 10 == 0)
                eventfd_write(stall_event_fd, 1);
            continue;
        }

        int video_dev_fd = open(VIDEO_DEV, O_RDWR);
        if (video_dev_fd < 0)
        {
            log_error("failed to open video capture device %s: %s", VIDEO_DEV, strerror(errno));
            usleep(1000000);
            continue;
        }
        log_info("opened video capture device %s", VIDEO_DEV);

        uint32_t width = detected_width;
        uint32_t height = detected_height;
        uint32_t fps = detected_fps;
        struct v4l2_format fmt;
        memset(&fmt, 0, sizeof(struct v4l2_format));
        fmt.type = type;
        fmt.fmt.pix_mp.width = width;
        fmt.fmt.pix_mp.height = height;
        fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_YUYV;
        fmt.fmt.pix_mp.field = V4L2_FIELD_ANY;
        set_v4l2_yuv_colorimetry(&fmt.fmt.pix_mp);

        if (ioctl(video_dev_fd, VIDIOC_S_FMT, &fmt) < 0)
        {
            log_error("Set format fail: %s", strerror(errno));
            usleep(100000); // Sleep for 100 milliseconds
            close(video_dev_fd);
            continue;
        }
        capture_stride_px = fmt.fmt.pix_mp.plane_fmt[0].bytesperline / 2;
        log_info("capture stride: %u bytes per line, %u px", fmt.fmt.pix_mp.plane_fmt[0].bytesperline, capture_stride_px);
        if (capture_stride_px % 8 != 0)
            log_warn("capture stride of %u px is not encoder aligned; this width will shear", capture_stride_px);
        log_info("capture colorimetry: colorspace=%u ycbcr_enc=%u quantization=%u xfer=%u",
                 fmt.fmt.pix_mp.colorspace, fmt.fmt.pix_mp.ycbcr_enc,
                 fmt.fmt.pix_mp.quantization, fmt.fmt.pix_mp.xfer_func);

        if (fmt.fmt.pix_mp.plane_fmt[0].sizeimage > input_buffer_size)
        {
            log_error("a %ux%u frame of %u bytes does not fit a capture buffer of %u bytes",
                      width, height, fmt.fmt.pix_mp.plane_fmt[0].sizeimage, input_buffer_size);
            close(video_dev_fd);
            usleep(1000000);
            continue;
        }

        struct v4l2_buffer buf;

        struct v4l2_requestbuffers req;
        req.count = input_buffer_count;
        req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        req.memory = V4L2_MEMORY_DMABUF;

        if (ioctl(video_dev_fd, VIDIOC_REQBUFS, &req) < 0)
        {
            log_error("VIDIOC_REQBUFS failed: %s", strerror(errno));
            close(video_dev_fd);
            return (void *)errno;
        }
        log_info("VIDIOC_REQBUFS successful");

        struct buffer buffers[3] = {};
        bool retry_setup = false;
        log_info("allocated buffers");

        for (int i = 0; i < input_buffer_count; i++)
        {
            struct v4l2_plane *planes_buffer = &buffers[i].plane_buffer;
            memset(planes_buffer, 0, sizeof(struct v4l2_plane));

            memset(&buf, 0, sizeof(buf));
            buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
            buf.memory = V4L2_MEMORY_DMABUF;
            buf.m.planes = planes_buffer;
            buf.length = 1;
            buf.index = i;

            if (-1 == ioctl(video_dev_fd, VIDIOC_QUERYBUF, &buf))
            {
                log_error("VIDIOC_QUERYBUF failed: %s", strerror(errno));
                retry_setup = true;
                break;
            }
            log_info("VIDIOC_QUERYBUF successful for buffer %d", i);

            log_info("plane: length = %d", planes_buffer->length);
            log_info("plane: offset = %d", planes_buffer->m.mem_offset);

            // QUERYBUF can include padded lines missing from sizeimage.
            // Never wait for a block: stop must still be able to join us.
            MB_BLK blk = NULL;
            if (planes_buffer->length > 0 && planes_buffer->length <= input_buffer_size)
                blk = RK_MPI_MB_GetMB(memPool, planes_buffer->length, RK_FALSE);
            if (blk == NULL)
            {
                log_error("get mb blk failed: a %ux%u frame needs %u bytes, capture buffers hold %u",
                          width, height, planes_buffer->length, VIDEO_CAPTURE_MAX_BYTES);
                retry_setup = true;
                break;
            }
            log_info("Got memory block for buffer %d", i);

            buffers[i].mb_blk = blk;

            RK_S32 buf_fd = (RK_MPI_MB_Handle2Fd(blk));
            if (buf_fd < 0)
            {
                log_error("RK_MPI_MB_Handle2Fd failed!");
                retry_setup = true;
                break;
            }
            log_info("Converted memory block to file descriptor for buffer %d", i);
            planes_buffer->m.fd = buf_fd;
        }
        if (retry_setup)
        {
            close(video_dev_fd);
            release_capture_buffers(buffers);
            usleep(1000000);
            continue;
        }

        for (int i = 0; i < input_buffer_count; ++i)
        {
            struct v4l2_buffer buf;
            memset(&buf, 0, sizeof(buf));
            buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
            buf.memory = V4L2_MEMORY_DMABUF;
            buf.length = 1;
            buf.index = i;
            buf.m.planes = &buffers[i].plane_buffer;
            if (ioctl(video_dev_fd, VIDIOC_QBUF, &buf) < 0)
            {
                log_error("VIDIOC_QBUF failed: %s", strerror(errno));
                release_capture_buffers(buffers);
                close(video_dev_fd);
                return (void *)errno;
            }
            log_info("VIDIOC_QBUF successful for buffer %d", i);
        }

        if (ioctl(video_dev_fd, VIDIOC_STREAMON, &type) < 0)
        {
            log_error("VIDIOC_STREAMON failed: %s", strerror(errno));
            release_capture_buffers(buffers);
            close(video_dev_fd);
            return (void *)errno;
        }

        struct v4l2_plane tmp_plane;

        // Set VENC parameters
        RK_S32 ret = venc_start(width, height, fps);
        if (ret != RK_SUCCESS)
        {
            log_error("Set VENC parameters failed with %#x", ret);
            goto cleanup;
        }
        pthread_mutex_lock(&snapshot_encode_mutex);
        snapshot_stream_active = true;
        pthread_mutex_unlock(&snapshot_encode_mutex);

        fd_set fds;
        struct timeval tv;
        int r;
        uint32_t num = 0;
        uint32_t frame_credit = 0; // see frame_due
        VIDEO_FRAME_INFO_S stFrame;
        memset(&stFrame, 0, sizeof(VIDEO_FRAME_INFO_S));
        stFrame.stVFrame.u32Width = width;
        stFrame.stVFrame.u32Height = height;
        stFrame.stVFrame.u32VirWidth = venc_vir_width(width);
        stFrame.stVFrame.u32VirHeight = RK_ALIGN_16(height);
        stFrame.stVFrame.enField = VIDEO_FIELD_FRAME;
        stFrame.stVFrame.enPixelFormat = RK_FMT_YUV422_YUYV;
        stFrame.stVFrame.enVideoFormat = VIDEO_FORMAT_LINEAR;
        stFrame.stVFrame.enCompressMode = COMPRESS_MODE_NONE;
        stFrame.stVFrame.enDynamicRange = DYNAMIC_RANGE_SDR8;
        stFrame.stVFrame.enColorGamut = COLOR_GAMUT_BT601;

        set_realtime_priority("capture");
        frame_clock_t frame_clock = {0};
        uint32_t next_index = 0;
        // What was decided about the frame the capture writes next.
        enum { NEXT_OPEN, NEXT_ENCODING, NEXT_LEFT_OUT } next_frame = NEXT_OPEN;
        int stalled_waits = 0;
        RK_U64 last_pts = 0;

        while (streaming_flag)
        {
            RK_U64 encode_at;
            bool can_lead = next_frame == NEXT_OPEN && frame_clock_next_encode(&frame_clock, height, &encode_at);
            RK_U64 wait_us = STALL_US;
            if (can_lead)
            {
                RK_U64 now = get_us();
                wait_us = encode_at > now ? encode_at - now : 0;
            }

            FD_ZERO(&fds);
            FD_SET(video_dev_fd, &fds);
            FD_SET(stop_event_fd, &fds);
            tv.tv_sec = wait_us / 1000000;
            tv.tv_usec = wait_us % 1000000;

            r = select((video_dev_fd > stop_event_fd ? video_dev_fd : stop_event_fd) + 1, &fds, NULL, NULL, &tv);
            if (r == 0 && can_lead)
            {
                RK_U64 pts = frame_clock.start_us + frame_clock.period_us;
                if (pts <= last_pts)
                    pts = last_pts + 1;
                if (!frame_due(&frame_credit, fps, get_us()))
                {
                    next_frame = NEXT_LEFT_OUT;
                }
                else if (send_frame(&stFrame, buffers[next_index].mb_blk, pts, num) == RK_SUCCESS)
                {
                    last_pts = pts;
                    num++;
                    next_frame = NEXT_ENCODING;
                }
                else
                {
                    frame_clock.settled = 0;
                }
                continue;
            }
            if (r == 0 && ++stalled_waits < 1000000 / STALL_US)
            {
                eventfd_write(stall_event_fd, 1);
                continue;
            }
            if (r == 0)
            {
                log_info("select timeout");
                ensure_sleep_mode_disabled();
                break;
            }
            if (r == -1)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                log_error("select in video streaming");
                break;
            }
            if (!FD_ISSET(video_dev_fd, &fds))
                continue;
            memset(&buf, 0, sizeof(buf));
            buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
            buf.memory = V4L2_MEMORY_DMABUF;
            buf.m.planes = &tmp_plane;
            buf.length = 1;
            if (ioctl(video_dev_fd, VIDIOC_DQBUF, &buf) < 0)
            {
                log_error("VIDIOC_DQBUF failed: %s", strerror(errno));
                break;
            }
            log_trace("got frame, bytesused = %d", tmp_plane.bytesused);
            stalled_waits = 0;
            RK_U64 done_us = get_us();
            RK_U64 start_us = (RK_U64)buf.timestamp.tv_sec * 1000000 + buf.timestamp.tv_usec;
            const bool expected = buf.index == next_index && buf.sequence == frame_clock.last_sequence + 1;
            const bool decided = next_frame != NEXT_OPEN && expected;
            const bool encoded = next_frame == NEXT_ENCODING;
            if (next_frame != NEXT_OPEN && !expected)
                log_info("early encode missed: expected buffer %u, got %u", next_index, buf.index);
            next_frame = NEXT_OPEN;
            next_index = (buf.index + 1) % input_buffer_count;
            bool was_settled = frame_clock.settled > 0;
            frame_clock_update(&frame_clock, start_us, done_us, buf.sequence);
            if (was_settled && frame_clock.settled == 0)
                eventfd_write(stall_event_fd, 1);
            if (tm_on())
            {
                pthread_mutex_lock(&tm_mutex);
                tm_add(&tm_cap, (uint32_t)(done_us - start_us));
                pthread_mutex_unlock(&tm_mutex);
            }

            stFrame.stVFrame.pMbBlk = buffers[buf.index].mb_blk;
            // A frame that starts later than predicted was encoded before its
            // last lines arrived: encode it again (its turn is spent). A frame
            // left out early (D06, D18) stays out.
            const bool late = decided && encoded && frame_clock.settled == 0 && start_us > last_pts;
            if (late || (!decided && frame_due(&frame_credit, fps, done_us)))
            {
                RK_U64 pts = start_us > last_pts ? start_us : last_pts + 1;
                if (send_frame(&stFrame, buffers[buf.index].mb_blk, pts, num) == RK_SUCCESS)
                    last_pts = pts;
                num++;
            }
            {
                const uint32_t stride = fmt.fmt.pix_mp.plane_fmt[0].bytesperline ? fmt.fmt.pix_mp.plane_fmt[0].bytesperline : width * 2;
                grab_serve(tmp_plane.m.fd, tmp_plane.length, width, height, stride);
            }
            snapshot_serve(tmp_plane.m.fd, &stFrame, width, height);
            jpeg_stream_serve(&stFrame, width, height);

            if (ioctl(video_dev_fd, VIDIOC_QBUF, &buf) < 0)
                log_error("failure VIDIOC_QBUF: %s", strerror(errno));
        }
    cleanup:
        log_info("cleaning up video capture device %s", VIDEO_DEV);
        if (ioctl(video_dev_fd, VIDIOC_STREAMOFF, &type) < 0)
        {
            log_error("VIDIOC_STREAMOFF failed: %s", strerror(errno));
        }

        // Explicitly free V4L2 buffer queue
        struct v4l2_requestbuffers req_free;
        memset(&req_free, 0, sizeof(req_free));
        req_free.count = 0;
        req_free.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        req_free.memory = V4L2_MEMORY_DMABUF;

        if (ioctl(video_dev_fd, VIDIOC_REQBUFS, &req_free) < 0)
        {
            log_error("Failed to free V4L2 buffers: %s", strerror(errno));
        }

        pthread_mutex_lock(&snapshot_encode_mutex);
        snapshot_stream_active = false;
        snapshot_close_channel();
        pthread_mutex_unlock(&snapshot_encode_mutex);
        jpeg_stream_close();
        venc_stop();

        for (int i = 0; i < input_buffer_count; i++)
        {
            if (buffers[i].mb_blk != NULL)
            {
                RK_MPI_MB_ReleaseMB((buffers + i)->mb_blk);
            }
        }

        log_info("closing video capture device %s", VIDEO_DEV);
        close(video_dev_fd);
    }

    log_info("video stream thread exiting");

    set_streaming_stopped(true);

    return NULL;
}

void video_shutdown()
{
    if (should_exit == true)
    {
        log_info("shutting down in progress already");
        return;
    }
    video_stop_streaming();

    should_exit = true;
    if (sub_dev_fd > 0)
    {
        shutdown(sub_dev_fd, SHUT_RDWR);
        log_info("Closed sub_dev_fd");
    }

    if (memPool != MB_INVALID_POOLID)
    {
        RK_MPI_MB_DestroyPool(memPool);
    }
    log_info("Destroyed memory pool");

    pthread_mutex_destroy(&streaming_mutex);
    log_info("Destroyed streaming mutex");
}

static bool detect_format(void);

static void video_start_streaming_locked()
{
    log_info("starting video streaming");
    if (streaming_thread != NULL)
    {
        if (get_streaming_stopped() == false) {
            log_warn("video streaming already started");
            return;
        }
        // The thread ended by itself: a capture setup step failed (for
        // example VIDIOC_STREAMON) and it returned without being stopped. A
        // select timeout does not end it. Reap it and start a new one:
        // refusing here left video off until the app restarted.
        log_warn("video streaming thread had exited on its own; starting it again");
        pthread_join(*streaming_thread, NULL);
        free(streaming_thread);
        streaming_thread = NULL;
    }

    pthread_t *new_thread = malloc(sizeof(pthread_t));
    if (new_thread == NULL)
    {
        log_error("Failed to allocate memory for streaming thread");
        return;
    }

    set_streaming_flag(true);
    // Running from now on: a start before the thread gets going must not take
    // it for one that has ended and join it.
    set_streaming_stopped(false);
    int result = pthread_create(new_thread, NULL, run_video_stream, NULL);
    if (result != 0)
    {
        log_error("Failed to create streaming thread: %s", strerror(result));
        set_streaming_flag(false);
        set_streaming_stopped(true);
        free(new_thread);
        return;
    }

    // Only set streaming_thread after successful creation
    streaming_thread = new_thread;
}

static void wait_for_signal(void)
{
    struct v4l2_dv_timings dv_timings;
    RK_U64 deadline = get_us() + SIGNAL_LOCK_TIMEOUT_US;
    memset(&dv_timings, 0, sizeof(dv_timings));
    while (ioctl(sub_dev_fd, VIDIOC_QUERY_DV_TIMINGS, &dv_timings) != 0 && errno != ERANGE && get_us() < deadline)
        usleep(5000);
    detect_format();
}

void video_start_streaming()
{
    if (ensure_sleep_mode_disabled())
        wait_for_signal();

    pthread_mutex_lock(&video_lifecycle_mutex);
    video_start_streaming_locked();
    pthread_mutex_unlock(&video_lifecycle_mutex);
}

static void video_stop_streaming_locked()
{
    if (streaming_thread == NULL) {
        log_info("video streaming already stopped");
        return;
    }

    log_info("stopping video streaming");
    set_streaming_flag(false);

    log_info("waiting for video streaming thread to exit");
    pthread_join(*streaming_thread, NULL);
    free(streaming_thread);
    streaming_thread = NULL;

    log_info("video streaming stopped");
}

void video_stop_streaming()
{
    pthread_mutex_lock(&video_lifecycle_mutex);
    video_stop_streaming_locked();
    pthread_mutex_unlock(&video_lifecycle_mutex);
}

uint8_t video_get_streaming_status() {
    // streaming flag can be false when stopping streaming
    if (get_streaming_flag() == true) return 1;
    if (get_streaming_stopped() == false) return 2;
    return 0;
}

void video_restart_streaming()
{
    pthread_mutex_lock(&video_lifecycle_mutex);
    uint8_t streaming_status = video_get_streaming_status();
    // 0 = stopped, 1 = running, 2 = stopping

    if (streaming_status == 0)
    {
        log_info("will not restart video streaming because it's stopped");
        pthread_mutex_unlock(&video_lifecycle_mutex);
        return;
    }

    if (streaming_status == 1 || streaming_status == 2) {
        video_stop_streaming_locked();
    }

    video_start_streaming_locked();
    pthread_mutex_unlock(&video_lifecycle_mutex);
}

static pthread_mutex_t detect_mutex = PTHREAD_MUTEX_INITIALIZER;

static double timings_fps(const struct v4l2_bt_timings *bt)
{
    return (double)bt->pixelclock / ((bt->height + bt->vfrontporch + bt->vsync + bt->vbackporch) *
                                     (bt->width + bt->hfrontporch + bt->hsync + bt->hbackporch));
}

static uint32_t rounded_fps(double fps)
{
    return fps < 1 ? 1 : (uint32_t)(fps + 0.5);
}

static bool is_detected_fps(uint32_t fps)
{
    return fps <= detected_fps + 1 && fps + 1 >= detected_fps;
}

static bool detect_format(void)
{
    struct v4l2_dv_timings dv_timings;
    bool ok = true;

    pthread_mutex_lock(&detect_mutex);
    memset(&dv_timings, 0, sizeof(dv_timings));
    if (ioctl(sub_dev_fd, VIDIOC_QUERY_DV_TIMINGS, &dv_timings) != 0)
    {
        detected_signal = false;
        if (errno == ENOLINK)
        {
            // No timings could be detected because no signal was found.
            log_info("HDMI status: no signal");
            video_report_format(false, "no_signal", 0, 0, 0);
        }
        else if (errno == ENOLCK)
        {
            // The signal was unstable and the hardware could not lock on to it.
            log_info("HDMI status: no lock");
            video_report_format(false, "no_lock", 0, 0, 0);
        }
        else if (errno == ERANGE)
        {
            // Timings were found, but they are out of range of the hardware capabilities.
            log_warn("HDMI status: out of range");
            video_report_format(false, "out_of_range", 0, 0, 0);
        }
        else
        {
            log_error("error VIDIOC_QUERY_DV_TIMINGS: %s", strerror(errno));
            ok = false;
        }
    }
    else if ((uint64_t)dv_timings.bt.width * RK_ALIGN_16((uint64_t)dv_timings.bt.height) * 2 > input_buffer_size)
    {
        // A YUYV frame of this size, at 2 bytes for each pixel, does not
        // fit a capture buffer. The driver pads it to 16 lines (3168x1320
        // needs 1328 lines).
        log_warn("HDMI status: %ux%u is out of range", dv_timings.bt.width, dv_timings.bt.height);
        bool had_signal = detected_signal;
        detected_signal = false;
        video_report_format(false, "out_of_range", 0, 0, 0);
        if (had_signal)
        {
            // The capture of the previous format stops.
            video_restart_streaming();
        }
    }
    else
    {
        log_info("Active width: %d", dv_timings.bt.width);
        log_info("Active height: %d", dv_timings.bt.height);
        double frames_per_second = timings_fps(&dv_timings.bt);
        log_info("Frames per second: %.2f fps", frames_per_second);

        // Round to nearest integer for the encoder rate control. CVT-RB
        // sources land a touch under (e.g. 119.91); rounding keeps the
        // encoder sized for the nominal rate.
        uint32_t fps_int = rounded_fps(frames_per_second);
        // Tolerate ±1 fps wobble between SOURCE_CHANGE events without
        // tearing down the pipeline.
        bool fps_changed = !is_detected_fps(fps_int);
        bool should_restart = dv_timings.bt.width != detected_width || dv_timings.bt.height != detected_height || fps_changed || !detected_signal;

        detected_width = dv_timings.bt.width;
        detected_height = dv_timings.bt.height;
        if (dv_timings.bt.pixelclock > 0)
            detected_line_ns = (uint32_t)((RK_U64)V4L2_DV_BT_FRAME_WIDTH(&dv_timings.bt) * 1000000000ull / dv_timings.bt.pixelclock);
        detected_fps = fps_int;
        detected_signal = true;
        video_report_format(true, NULL, detected_width, detected_height, frames_per_second);

        if (should_restart) {
            log_info("restarting video streaming due to format change");
            video_restart_streaming();
        }
    }
    pthread_mutex_unlock(&detect_mutex);
    return ok;
}

static bool same_mode(const struct v4l2_bt_timings *a, const struct v4l2_bt_timings *b)
{
    return a->width == b->width && a->height == b->height && a->pixelclock == b->pixelclock &&
           V4L2_DV_BT_FRAME_WIDTH(a) == V4L2_DV_BT_FRAME_WIDTH(b) &&
           V4L2_DV_BT_FRAME_HEIGHT(a) == V4L2_DV_BT_FRAME_HEIGHT(b);
}

static bool is_detected_mode(const struct v4l2_bt_timings *bt)
{
    return detected_signal && bt->width == detected_width && bt->height == detected_height &&
           is_detected_fps(rounded_fps(timings_fps(bt)));
}

static void take_new_signal(void)
{
    struct v4l2_dv_timings timings, first;
    memset(&first, 0, sizeof(first));
    if (ioctl(sub_dev_fd, VIDIOC_QUERY_DV_TIMINGS, &first) != 0 || is_detected_mode(&first.bt))
        return;
    for (int waited_ms = 0; waited_ms < NEW_MODE_STABLE_MS; waited_ms += STALL_POLL_MS)
    {
        usleep(STALL_POLL_MS * 1000);
        memset(&timings, 0, sizeof(timings));
        if (ioctl(sub_dev_fd, VIDIOC_QUERY_DV_TIMINGS, &timings) != 0 || !same_mode(&timings.bt, &first.bt))
            return;
    }
    if (ioctl(sub_dev_fd, VIDIOC_S_DV_TIMINGS, &timings) != 0)
    {
        log_error("error VIDIOC_S_DV_TIMINGS: %s", strerror(errno));
        return;
    }
    detect_format();
}

static void wait_for_source_change(void)
{
    RK_U64 stalled_until = 0;
    while (!should_exit)
    {
        struct pollfd fds[] = {
            {.fd = sub_dev_fd, .events = POLLPRI},
            {.fd = stall_event_fd, .events = POLLIN},
        };
        bool stalled = get_us() < stalled_until;
        if (poll(fds, 2, stalled ? STALL_POLL_MS : -1) < 0 && errno != EINTR)
            return;
        if (fds[0].revents)
            return;
        eventfd_t count;
        if (fds[1].revents && eventfd_read(stall_event_fd, &count) == 0)
            stalled_until = get_us() + 2 * STALL_US;
        if (stalled)
            take_new_signal();
    }
}

void *run_detect_format(void *arg)
{
    struct v4l2_event_subscription sub;
    struct v4l2_event ev;

    memset(&sub, 0, sizeof(sub));
    sub.type = V4L2_EVENT_SOURCE_CHANGE;
    if (ioctl(sub_dev_fd, VIDIOC_SUBSCRIBE_EVENT, &sub) == -1)
    {
        log_error("cannot subscribe to event");
        goto exit;
    }

    while (!should_exit)
    {
        ensure_sleep_mode_disabled();
        if (!detect_format())
        {
            sleep(1);
            continue;
        }

        wait_for_source_change();
        memset(&ev, 0, sizeof(ev));
        if (ioctl(sub_dev_fd, VIDIOC_DQEVENT, &ev) != 0)
        {
            log_error("failed to VIDIOC_DQEVENT: %s", strerror(errno));
            break;
        }
        log_info("New event of type %u", ev.type);
        if (ev.type != V4L2_EVENT_SOURCE_CHANGE)
        {
            continue;
        }
        log_info("source change detected!");
    }
exit:
    close(sub_dev_fd);
    return NULL;
}


// Drops runtime overrides (video_set_encoder_params). Applies at the next
// channel start; callers stop or restart the stream right after.
void video_reset_encoder_params(void)
{
    pthread_mutex_lock(&venc_params_mutex);
    const jetkvm_venc_params_t *d = &venc_params_defaults;
    const jetkvm_venc_params_t *p = &venc_params;
    const bool changed = p->min_qp != d->min_qp || p->max_qp != d->max_qp ||
                         p->gop_seconds != d->gop_seconds || p->aq != d->aq ||
                         p->max_fps != d->max_fps || p->bitrate_kbps != d->bitrate_kbps ||
                         p->max_bitrate_kbps != d->max_bitrate_kbps || p->still_qp != d->still_qp ||
                         p->auto_refresh != d->auto_refresh || p->pace_kbps != d->pace_kbps;
    venc_params = venc_params_defaults;
    pthread_mutex_unlock(&venc_params_mutex);
    if (changed)
    {
        log_notice("encoder params reset to defaults");
    }
}

void video_set_quality_factor(float factor)
{
    quality_factor = factor;

    // A quality change from the UI should take full effect: drop any runtime
    // overrides a client's quality governor left behind.
    video_reset_encoder_params();

    // Live, as upstream does since #2011; the stream restarts only if that
    // fails. No running channel: the next venc_start() picks the values up.
    pthread_mutex_lock(&venc_state_mutex);
    const jetkvm_venc_params_t params = venc_get_params();
    const bool applied = !venc_running || venc_apply_live_locked(&params);
    pthread_mutex_unlock(&venc_state_mutex);
    if (!applied)
        video_restart_streaming();
}

float video_get_quality_factor() {
    return quality_factor;
}

int video_set_encoder_params(const jetkvm_venc_params_t *params)
{
    if (params == NULL || !venc_params_valid(params))
    {
        return -1;
    }

    pthread_mutex_lock(&venc_state_mutex);
    pthread_mutex_lock(&venc_params_mutex);
    venc_params = *params;
    pthread_mutex_unlock(&venc_params_mutex);
    log_notice("encoder params set: qp %d-%d (still %d, auto refresh %s), gop %.1f s, aq %s, max fps %d, bitrate %d/%d kbps (0 = auto)",
               params->min_qp, params->max_qp, params->still_qp, params->auto_refresh ? "on" : "off", params->gop_seconds,
               params->aq ? "rockchip default" : "off", params->max_fps,
               params->bitrate_kbps, params->max_bitrate_kbps);
    // No running channel: the next venc_start() picks the values up.
    const bool applied = !venc_running || venc_apply_live_locked(params);
    pthread_mutex_unlock(&venc_state_mutex);

    if (!applied)
    {
        // Same path as video_set_quality_factor: restarts capture + VENC
        // only; EDID and HDMI hot-plug are untouched.
        log_notice("live VENC update failed, restarting the stream");
        video_restart_streaming();
    }
    return 0;
}

// A client rect aligned outward to the encoder's 16-pixel blocks (a ROI
// covers whole blocks; this one covers every block the rect touches) and
// clipped to the frame. False if it does not start inside the frame.
static bool region_rect(const jetkvm_rect_t *r, RK_U32 width, RK_U32 height, RECT_S *out)
{
    if (r->x < 0 || r->y < 0 || r->w < 1 || r->h < 1 || (RK_U32)r->x >= width || (RK_U32)r->y >= height)
    {
        return false;
    }
    const RK_U32 x = (RK_U32)r->x & ~15u, y = (RK_U32)r->y & ~15u;
    const uint64_t right = RK_ALIGN_16((uint64_t)r->x + (uint64_t)r->w);
    const uint64_t bottom = RK_ALIGN_16((uint64_t)r->y + (uint64_t)r->h);
    out->s32X = (RK_S32)x;
    out->s32Y = (RK_S32)y;
    out->u32Width = (right < width ? (RK_U32)right : width) - x;
    out->u32Height = (bottom < height ? (RK_U32)bottom : height) - y;
    return true;
}

// Queues a client-driven refresh for the encoder output thread (see region).
int video_refresh_regions(const jetkvm_rect_t *rects, int count, int qp, int frames)
{
    if (count < 0 || count > REGION_MAX || qp < 1 || qp > 51 || frames < 1 || frames > REGION_MAX_FRAMES)
    {
        return JETKVM_REFRESH_INVALID;
    }
    RECT_S clipped[REGION_MAX];
    uint64_t area = 0;
    pthread_mutex_lock(&venc_state_mutex);
    int ret = venc_running ? 0 : JETKVM_REFRESH_NOT_STREAMING;
    for (int i = 0; ret == 0 && i < count; i++)
    {
        if (region_rect(&rects[i], venc_live.width, venc_live.height, &clipped[i]))
            area += (uint64_t)clipped[i].u32Width * clipped[i].u32Height;
        else
            ret = JETKVM_REFRESH_OUTSIDE;
    }
    if (ret == 0)
    {
        memcpy(region.rects, clipped, (size_t)count * sizeof(clipped[0]));
        region.count = (unsigned)count;
        region.qp = qp;
        region.frames = (unsigned)frames;
        region.pending = true;
    }
    pthread_mutex_unlock(&venc_state_mutex);
    if (ret == 0 && count == 0)
        log_notice("region refresh: full frame, qp %d", qp);
    else if (ret == 0)
        log_notice("region refresh: %d rects, %llu px, qp %d, %d frames", count, (unsigned long long)area, qp, frames);
    return ret;
}

void video_get_encoder_status(jetkvm_venc_status_t *status)
{
    memset(status, 0, sizeof(*status));
    status->params = venc_get_params();
    // The running channel's values; otherwise what the next start will use.
    pthread_mutex_lock(&venc_state_mutex);
    if (venc_running)
    {
        status->source_fps = venc_live.source_fps;
        status->encode_fps = venc_live.encode_fps;
        status->gop_frames = venc_live.gop;
        status->effective_bitrate_kbps = venc_live.bitrate;
        status->effective_max_bitrate_kbps = venc_live.max_bitrate;
    }
    pthread_mutex_unlock(&venc_state_mutex);
    if (status->encode_fps == 0)
    {
        status->source_fps = detected_fps;
        status->encode_fps = venc_encode_fps(detected_fps, status->params.max_fps);
        status->gop_frames = venc_gop_frames(status->encode_fps, status->params.gop_seconds);
        RK_U32 bitrate, max_bitrate;
        venc_bitrates(&status->params, detected_width, detected_height, &bitrate, &max_bitrate);
        status->effective_bitrate_kbps = bitrate;
        status->effective_max_bitrate_kbps = max_bitrate;
    }
    status->codec = codec_type;
    status->streaming = video_get_streaming_status() == 1;
}

void video_set_codec_type(int type) {
    codec_type = type;
}

int video_get_codec_type() {
    return codec_type;
}
