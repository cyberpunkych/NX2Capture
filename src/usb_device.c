#include "nx2/usb_device.h"

#include "nx2/capture.h"
#include "nx2/usb_proto.h"
#include "nx2/video.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SWITCH__)
#include <switch.h>
#include <switch/services/usb.h>
#endif

#define USB_STACK_SIZE (1024 * 1024)
#define USB_CHUNK 4096u
#define USB_WAIT_NS 50000000ULL
#define USB_LOG_LINES 48
#define USB_LOG_LINE 160

typedef struct {
    Mutex lock;
    Thread thread;
    void *stack;
    int started;
    int stop;
    int ready;
    int shot_req;
    int shot_rgba;
    int shot_ready;
    int shot_failed;
    uint32_t fail_code;
    char fail_msg[96];
    uint8_t *rgba;
    uint32_t rgba_bytes;
    uint32_t width;
    uint32_t height;
    int telem_on;
    nx2_usb_telem telem;
    uint16_t view_w;
    uint16_t view_h;
} UsbDev;

static UsbDev g_usb;

static Mutex g_log_lock;
static int g_log_lock_ready;
static uint32_t g_log_seq;
static char g_log_lines[USB_LOG_LINES][USB_LOG_LINE];

static void log_lock_ensure(void)
{
    if (!g_log_lock_ready) {
        mutexInit(&g_log_lock);
        g_log_lock_ready = 1;
    }
}

void nx2_usb_device_publish_log(const char *line)
{
    uint32_t slot;
    if (!line)
        return;
    log_lock_ensure();
    mutexLock(&g_log_lock);
    slot = g_log_seq % USB_LOG_LINES;
    memset(g_log_lines[slot], 0, USB_LOG_LINE);
    strncpy(g_log_lines[slot], line, USB_LOG_LINE - 1);
    g_log_seq++;
    mutexUnlock(&g_log_lock);
}

#if defined(__SWITCH__)
static uint8_t *g_usb_rx;
static uint8_t *g_usb_tx;
static int g_rx_pending;
static u32 g_rx_urb;
static size_t g_rx_want;

static int usb_stop_requested(void)
{
    int stop;
    mutexLock(&g_usb.lock);
    stop = g_usb.stop;
    mutexUnlock(&g_usb.lock);
    return stop;
}

static int usb_write_all(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t off = 0;
    if (!g_usb_tx)
        return -1;
    while (off < len) {
        size_t chunk = len - off;
        u32 urb = 0;
        u32 transferred = 0;
        if (chunk > USB_CHUNK)
            chunk = USB_CHUNK;
        memcpy(g_usb_tx, p + off, chunk);
        if (R_FAILED(usbCommsWriteAsync(g_usb_tx, chunk, &urb, 0)))
            return -1;
        for (;;) {
            Result rc = eventWait(usbCommsGetWriteCompletionEvent(0), USB_WAIT_NS);
            if (R_SUCCEEDED(rc))
                break;
            if (usb_stop_requested())
                return -1;
        }
        if (R_FAILED(usbCommsGetWriteResult(urb, &transferred, 0)) || transferred == 0)
            return -1;
        off += transferred;
    }
    return 0;
}

static int usb_read_all(void *data, size_t len)
{
    uint8_t *p = (uint8_t *)data;
    size_t off = 0;
    if (!g_usb_rx)
        return -1;
    while (off < len) {
        size_t chunk = len - off;
        u32 transferred = 0;
        if (chunk > USB_CHUNK)
            chunk = USB_CHUNK;
        if (!g_rx_pending) {
            if (R_FAILED(usbCommsReadAsync(g_usb_rx, chunk, &g_rx_urb, 0)))
                return -1;
            g_rx_pending = 1;
            g_rx_want = chunk;
        }
        for (;;) {
            Result rc = eventWait(usbCommsGetReadCompletionEvent(0), USB_WAIT_NS);
            if (R_SUCCEEDED(rc))
                break;
            if (usb_stop_requested())
                return -1;
        }
        if (R_FAILED(usbCommsGetReadResult(g_rx_urb, &transferred, 0)) || transferred == 0) {
            g_rx_pending = 0;
            return -1;
        }
        if (transferred > g_rx_want)
            transferred = (u32)g_rx_want;
        memcpy(p + off, g_usb_rx, transferred);
        g_rx_pending = 0;
        off += transferred;
    }
    return 0;
}

static int usb_send(uint16_t type, uint32_t seq, const void *payload, uint32_t payload_len)
{
    nx2_usb_hdr hdr;
    uint8_t raw[NX2_USB_HDR_SIZE];
    memset(&hdr, 0, sizeof(hdr));
    hdr.version = NX2_USB_VERSION;
    hdr.type = type;
    hdr.seq = seq;
    hdr.payload_len = payload_len;
    if (nx2_usb_hdr_pack(&hdr, raw) != 0)
        return -1;
    if (usb_write_all(raw, sizeof(raw)) != 0)
        return -1;
    if (payload_len && payload && usb_write_all(payload, payload_len) != 0)
        return -1;
    return 0;
}

static int usb_send_error(uint32_t seq, uint32_t code, const char *msg)
{
    nx2_usb_error err;
    uint8_t payload[100];
    memset(&err, 0, sizeof(err));
    err.code = code;
    if (msg)
        memcpy(err.message, msg, 95);
    if (nx2_usb_error_pack(&err, payload, sizeof(payload)) < 0)
        return -1;
    return usb_send(NX2_USB_ERROR, seq, payload, 100);
}

static void usb_handle_hello(uint32_t seq)
{
    nx2_usb_hello hello;
    uint8_t payload[40];
    memset(&hello, 0, sizeof(hello));
    hello.proto_version = NX2_USB_VERSION;
    mutexLock(&g_usb.lock);
    hello.width = g_usb.view_w;
    hello.height = g_usb.view_h;
    mutexUnlock(&g_usb.lock);
    memcpy(hello.name, "NX2Capture-Vulkan", 17);
    nx2_usb_hello_pack(&hello, payload, sizeof(payload));
    usb_send(NX2_USB_HELLO_RSP, seq, payload, 40);
}

static void usb_handle_shot(uint32_t seq, const uint8_t *payload, uint32_t payload_len)
{
    int want_rgba = 0;
    uint8_t *rgba = NULL;
    uint32_t width = 0, height = 0, rgba_bytes = 0;
    uint8_t *png = NULL;
    uint32_t png_len = 0;
    nx2_usb_shot_info info;
    int spins;

    if (payload_len >= 1 && payload)
        want_rgba = payload[0] == NX2_USB_SHOT_RGBA;

    mutexLock(&g_usb.lock);
    if (g_usb.shot_req || g_usb.shot_ready) {
        mutexUnlock(&g_usb.lock);
        usb_send_error(seq, NX2_USB_ERR_BUSY, "screenshot already in progress");
        return;
    }
    g_usb.shot_req = 1;
    g_usb.shot_rgba = want_rgba;
    g_usb.shot_ready = 0;
    g_usb.shot_failed = 0;
    mutexUnlock(&g_usb.lock);

    for (spins = 0; spins < 500; spins++) {
        int ready, failed;
        mutexLock(&g_usb.lock);
        ready = g_usb.shot_ready;
        failed = g_usb.shot_failed;
        if (failed) {
            uint32_t code = g_usb.fail_code;
            char msg[96];
            memcpy(msg, g_usb.fail_msg, sizeof(msg));
            g_usb.shot_req = 0;
            g_usb.shot_failed = 0;
            mutexUnlock(&g_usb.lock);
            usb_send_error(seq, code, msg);
            return;
        }
        if (ready) {
            width = g_usb.width;
            height = g_usb.height;
            rgba_bytes = g_usb.rgba_bytes;
            rgba = (uint8_t *)malloc(rgba_bytes);
            if (rgba)
                memcpy(rgba, g_usb.rgba, rgba_bytes);
            g_usb.shot_ready = 0;
            g_usb.shot_req = 0;
            mutexUnlock(&g_usb.lock);
            break;
        }
        mutexUnlock(&g_usb.lock);
        svcSleepThread(10000000ull);
    }
    if (!rgba) {
        mutexLock(&g_usb.lock);
        g_usb.shot_req = 0;
        mutexUnlock(&g_usb.lock);
        usb_send_error(seq, NX2_USB_ERR_CAPTURE, "screenshot timed out");
        return;
    }

    memset(&info, 0, sizeof(info));
    info.width = width;
    info.height = height;
    if (want_rgba) {
        uint8_t *out;
        info.format = NX2_USB_SHOT_RGBA;
        info.nbytes = rgba_bytes;
        out = (uint8_t *)malloc(16u + rgba_bytes);
        if (!out) {
            free(rgba);
            usb_send_error(seq, NX2_USB_ERR_CAPTURE, "screenshot alloc failed");
            return;
        }
        nx2_usb_shot_info_pack(&info, out, 16);
        memcpy(out + 16, rgba, rgba_bytes);
        usb_send(NX2_USB_SCREENSHOT_RSP, seq, out, 16u + rgba_bytes);
        free(out);
    } else {
        uint8_t *out;
        if (nx2_cap_encode_png(width, height, rgba, width * 4u, &png, &png_len) != NX2_CAP_OK) {
            free(rgba);
            usb_send_error(seq, NX2_USB_ERR_CAPTURE, "png encode failed");
            return;
        }
        info.format = NX2_USB_SHOT_PNG;
        info.nbytes = png_len;
        out = (uint8_t *)malloc(16u + png_len);
        if (!out) {
            free(png);
            free(rgba);
            usb_send_error(seq, NX2_USB_ERR_CAPTURE, "screenshot alloc failed");
            return;
        }
        nx2_usb_shot_info_pack(&info, out, 16);
        memcpy(out + 16, png, png_len);
        usb_send(NX2_USB_SCREENSHOT_RSP, seq, out, 16u + png_len);
        free(out);
        free(png);
    }
    free(rgba);
}

static void fill_clip_status(nx2_usb_clip *clip)
{
    nx2_vid_status st;
    memset(clip, 0, sizeof(*clip));
    nx2_vid_get_status(&st);
    clip->recording = st.recording ? 1u : 0u;
    clip->streaming = st.streaming ? 1u : 0u;
    clip->frames = st.frames;
    clip->dropped = st.dropped;
    clip->width = st.width;
    clip->height = st.height;
    memcpy(clip->path, st.path, 127);
    clip->path[127] = '\0';
    clip->nbytes = 0;
}

static void usb_send_clip_status(uint32_t seq)
{
    nx2_usb_clip clip;
    uint8_t payload[156];
    fill_clip_status(&clip);
    if (nx2_usb_clip_pack(&clip, payload, sizeof(payload)) < 0) {
        usb_send_error(seq, NX2_USB_ERR_IO, "clip status pack failed");
        return;
    }
    usb_send(NX2_USB_CLIP_STATUS, seq, payload, 156);
}

static void usb_handle_clip_pull(uint32_t seq, const uint8_t *payload, uint32_t payload_len)
{
    (void)payload;
    (void)payload_len;
    usb_send_error(seq, NX2_USB_ERR_BAD_REQUEST,
                   "clips are written on the computer; use nx2cap record");
}

static int usb_maybe_stream_frame(uint32_t seq)
{
    const uint8_t *jpeg = NULL;
    uint32_t jpeg_len = 0, width = 0, height = 0;
    nx2_usb_stream_frame frame;
    uint8_t *out;
    if (!nx2_vid_take_stream_jpeg(&jpeg, &jpeg_len, &width, &height))
        return 0;
    out = (uint8_t *)malloc(12u + jpeg_len);
    if (!out) {
        nx2_vid_release_stream_jpeg();
        usb_send_error(seq, NX2_USB_ERR_IO, "stream buffer failed");
        return 1;
    }
    frame.width = width;
    frame.height = height;
    frame.nbytes = jpeg_len;
    nx2_usb_stream_frame_pack(&frame, out, 12);
    memcpy(out + 12, jpeg, jpeg_len);
    nx2_vid_release_stream_jpeg();
    usb_send(NX2_USB_STREAM_FRAME, seq, out, 12u + jpeg_len);
    free(out);
    return 1;
}

static void usb_maybe_telem(uint32_t seq)
{
    nx2_usb_telem telem;
    uint8_t payload[36];
    int on;
    mutexLock(&g_usb.lock);
    on = g_usb.telem_on;
    telem = g_usb.telem;
    mutexUnlock(&g_usb.lock);
    if (!on)
        return;
    nx2_usb_telem_pack(&telem, payload, sizeof(payload));
    usb_send(NX2_USB_TELEMETRY_SAMPLE, seq, payload, 36);
}

static void usb_thread_main(void *arg)
{
    uint8_t raw[NX2_USB_HDR_SIZE];
    uint8_t *payload = NULL;
    uint32_t payload_cap = 0;
    (void)arg;

    usbCommsSetErrorHandling(false);
    while (1) {
        nx2_usb_hdr hdr;
        int stop;
        mutexLock(&g_usb.lock);
        stop = g_usb.stop;
        mutexUnlock(&g_usb.lock);
        if (stop)
            break;

        if (usb_read_all(raw, sizeof(raw)) != 0) {
            svcSleepThread(20000000ull);
            continue;
        }
        if (nx2_usb_hdr_unpack(raw, &hdr) != 0)
            continue;
        if (hdr.payload_len > payload_cap) {
            uint8_t *n = (uint8_t *)realloc(payload, hdr.payload_len ? hdr.payload_len : 1);
            if (!n)
                continue;
            payload = n;
            payload_cap = hdr.payload_len;
        }
        if (hdr.payload_len && usb_read_all(payload, hdr.payload_len) != 0)
            continue;

        if (hdr.type == NX2_USB_HELLO_REQ || hdr.type == NX2_USB_PING) {
            if (hdr.type == NX2_USB_PING) {
                int on;
                if (usb_maybe_stream_frame(hdr.seq))
                    continue;
                mutexLock(&g_usb.lock);
                on = g_usb.telem_on;
                mutexUnlock(&g_usb.lock);
                if (on)
                    usb_maybe_telem(hdr.seq);
                else
                    usb_send(NX2_USB_PONG, hdr.seq, NULL, 0);
            } else {
                usb_handle_hello(hdr.seq);
            }
        } else if (hdr.type == NX2_USB_SCREENSHOT_REQ) {
            usb_handle_shot(hdr.seq, payload, hdr.payload_len);
        } else if (hdr.type == NX2_USB_TELEMETRY_START) {
            mutexLock(&g_usb.lock);
            g_usb.telem_on = 1;
            mutexUnlock(&g_usb.lock);
            usb_maybe_telem(hdr.seq);
        } else if (hdr.type == NX2_USB_TELEMETRY_STOP) {
            mutexLock(&g_usb.lock);
            g_usb.telem_on = 0;
            mutexUnlock(&g_usb.lock);
            usb_send(NX2_USB_PONG, hdr.seq, NULL, 0);
        } else if (hdr.type == NX2_USB_RECORD_START) {
            if (nx2_vid_record_start() != 0)
                usb_send_error(hdr.seq, NX2_USB_ERR_BUSY, "record start failed");
            else
                usb_send_clip_status(hdr.seq);
        } else if (hdr.type == NX2_USB_RECORD_STOP || hdr.type == NX2_USB_CLIP_SAVE) {
            nx2_vid_record_stop(NULL);
            usb_send_clip_status(hdr.seq);
        } else if (hdr.type == NX2_USB_CLIP_PULL) {
            usb_handle_clip_pull(hdr.seq, payload, hdr.payload_len);
        } else if (hdr.type == NX2_USB_STREAM_START) {
            if (nx2_vid_stream_start() != 0)
                usb_send_error(hdr.seq, NX2_USB_ERR_IO, "stream start failed");
            else
                usb_send_clip_status(hdr.seq);
        } else if (hdr.type == NX2_USB_STREAM_STOP) {
            nx2_vid_stream_stop();
            usb_send_clip_status(hdr.seq);
        } else if (hdr.type == NX2_USB_LOG_PULL) {
            uint32_t after = 0;
            uint32_t seq;
            uint32_t first;
            uint32_t count;
            uint32_t i;
            char *out;
            size_t used = 8;
            if (hdr.payload_len >= 4 && payload)
                after = (uint32_t)payload[0] | ((uint32_t)payload[1] << 8) |
                        ((uint32_t)payload[2] << 16) | ((uint32_t)payload[3] << 24);
            log_lock_ensure();
            mutexLock(&g_log_lock);
            seq = g_log_seq;
            first = after;
            if (seq > USB_LOG_LINES && first < seq - USB_LOG_LINES)
                first = seq - USB_LOG_LINES;
            if (first > seq)
                first = seq;
            count = seq - first;
            out = (char *)malloc(8u + count * USB_LOG_LINE);
            if (!out) {
                mutexUnlock(&g_log_lock);
                usb_send_error(hdr.seq, NX2_USB_ERR_IO, "log buffer failed");
            } else {
                out[0] = (char)seq;
                out[1] = (char)(seq >> 8);
                out[2] = (char)(seq >> 16);
                out[3] = (char)(seq >> 24);
                out[4] = (char)count;
                out[5] = (char)(count >> 8);
                out[6] = (char)(count >> 16);
                out[7] = (char)(count >> 24);
                for (i = 0; i < count; i++) {
                    const char *line = g_log_lines[(first + i) % USB_LOG_LINES];
                    size_t n = strlen(line);
                    memcpy(out + used, line, n);
                    used += n;
                    out[used++] = '\n';
                }
                mutexUnlock(&g_log_lock);
                usb_send(NX2_USB_LOG_DATA, hdr.seq, out, (uint32_t)used);
                free(out);
            }
        } else {
            usb_send_error(hdr.seq, NX2_USB_ERR_BAD_REQUEST, "unknown request");
        }

    }
    free(payload);
}
#endif

int nx2_usb_device_start(uint16_t width, uint16_t height)
{
#if defined(__SWITCH__)
    UsbCommsInterfaceInfo info;
    Result rc;

    memset(&g_usb, 0, sizeof(g_usb));
    mutexInit(&g_usb.lock);
    g_usb.view_w = width;
    g_usb.view_h = height;

    memset(&info, 0, sizeof(info));
    info.bInterfaceClass = USB_CLASS_VENDOR_SPEC;
    info.bInterfaceSubClass = USB_CLASS_VENDOR_SPEC;
    info.bInterfaceProtocol = 0;
    rc = usbCommsInitializeEx(1, &info, NX2_USB_VID, NX2_USB_PID);
    if (R_FAILED(rc))
        return -1;

    g_usb_rx = (uint8_t *)memalign(0x1000, USB_CHUNK);
    g_usb_tx = (uint8_t *)memalign(0x1000, USB_CHUNK);
    g_rx_pending = 0;
    if (!g_usb_rx || !g_usb_tx) {
        free(g_usb_rx);
        free(g_usb_tx);
        g_usb_rx = NULL;
        g_usb_tx = NULL;
        usbCommsExit();
        return -1;
    }

    g_usb.stack = memalign(0x1000, USB_STACK_SIZE);
    if (!g_usb.stack) {
        free(g_usb_rx);
        free(g_usb_tx);
        g_usb_rx = NULL;
        g_usb_tx = NULL;
        usbCommsExit();
        return -1;
    }
    rc = threadCreate(&g_usb.thread, usb_thread_main, NULL, g_usb.stack, USB_STACK_SIZE, 0x2C, -2);
    if (R_FAILED(rc)) {
        free(g_usb.stack);
        free(g_usb_rx);
        free(g_usb_tx);
        g_usb_rx = NULL;
        g_usb_tx = NULL;
        usbCommsExit();
        return -1;
    }
    rc = threadStart(&g_usb.thread);
    if (R_FAILED(rc)) {
        threadClose(&g_usb.thread);
        free(g_usb.stack);
        free(g_usb_rx);
        free(g_usb_tx);
        g_usb_rx = NULL;
        g_usb_tx = NULL;
        usbCommsExit();
        return -1;
    }
    g_usb.started = 1;
    g_usb.ready = 1;
    return 0;
#else
    (void)width;
    (void)height;
    return -1;
#endif
}

void nx2_usb_device_stop(void)
{
#if defined(__SWITCH__)
    if (!g_usb.started)
        return;
    mutexLock(&g_usb.lock);
    g_usb.stop = 1;
    mutexUnlock(&g_usb.lock);
    /* The worker waits on USB with a timeout, so it can observe stop
     * without a forever usbCommsRead. Join first, then tear the service
     * down. Calling usbCommsExit while the worker is blocked in a
     * synchronous read can hang Plus exit. */
    threadWaitForExit(&g_usb.thread);
    threadClose(&g_usb.thread);
    usbCommsExit();
    free(g_usb.rgba);
    free(g_usb.stack);
    free(g_usb_rx);
    free(g_usb_tx);
    g_usb_rx = NULL;
    g_usb_tx = NULL;
    g_rx_pending = 0;
    memset(&g_usb, 0, sizeof(g_usb));
#endif
}

int nx2_usb_device_ready(void)
{
    return g_usb.ready;
}

void nx2_usb_device_publish_stats(const nx2_tel_stats *stats)
{
    if (!stats || !g_usb.started)
        return;
    mutexLock(&g_usb.lock);
    g_usb.telem.frame_count = stats->frame_count;
    g_usb.telem.instant_fps = (float)stats->instant_fps;
    g_usb.telem.average_fps = (float)stats->average_fps;
    g_usb.telem.frame_time_ms = (float)stats->frame_time_ms;
    g_usb.telem.cpu_prepare_ms = (float)stats->cpu_prepare_ms;
    if (stats->gpu_time_ms.state == NX2_TEL_AVAILABLE) {
        g_usb.telem.gpu_available = 1;
        g_usb.telem.gpu_time_ms = (float)stats->gpu_time_ms.value;
    } else {
        g_usb.telem.gpu_available = 0;
        g_usb.telem.gpu_time_ms = 0.0f;
    }
    mutexUnlock(&g_usb.lock);
}

int nx2_usb_device_take_shot_request(int *want_rgba)
{
    int req;
    if (!g_usb.started)
        return 0;
    mutexLock(&g_usb.lock);
    req = g_usb.shot_req && !g_usb.shot_ready;
    if (req && want_rgba)
        *want_rgba = g_usb.shot_rgba;
    mutexUnlock(&g_usb.lock);
    return req;
}

void nx2_usb_device_submit_shot(const uint8_t *rgba, uint32_t width, uint32_t height)
{
    uint32_t bytes;
    uint8_t *n;
    if (!g_usb.started || !rgba || width == 0 || height == 0)
        return;
    bytes = width * height * 4u;
    mutexLock(&g_usb.lock);
    if (g_usb.rgba_bytes < bytes) {
        n = (uint8_t *)realloc(g_usb.rgba, bytes);
        if (!n) {
            g_usb.shot_failed = 1;
            g_usb.fail_code = NX2_USB_ERR_CAPTURE;
            memcpy(g_usb.fail_msg, "screenshot alloc failed", 24);
            mutexUnlock(&g_usb.lock);
            return;
        }
        g_usb.rgba = n;
        g_usb.rgba_bytes = bytes;
    }
    memcpy(g_usb.rgba, rgba, bytes);
    g_usb.width = width;
    g_usb.height = height;
    g_usb.shot_ready = 1;
    mutexUnlock(&g_usb.lock);
}

void nx2_usb_device_fail_shot(uint32_t code, const char *message)
{
    if (!g_usb.started)
        return;
    mutexLock(&g_usb.lock);
    g_usb.shot_failed = 1;
    g_usb.fail_code = code;
    memset(g_usb.fail_msg, 0, sizeof(g_usb.fail_msg));
    if (message)
        memcpy(g_usb.fail_msg, message, 95);
    mutexUnlock(&g_usb.lock);
}

#if !defined(__SWITCH__)
/* Host builds do not start usb:ds. Log lines stay in the RAM ring. */
#endif
