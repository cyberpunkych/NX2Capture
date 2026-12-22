#include "nx2/video.h"
#include "nx2/capture.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>

#if defined(__SWITCH__)
#include <malloc.h>
#include <switch.h>
#endif

#define VID_STACK_SIZE (1024 * 1024)
#define VID_RING 2
#define VID_USB_Q 8

typedef struct {
    uint8_t *rgba;
    uint32_t bytes;
    int filled;
    int format;
} VidSlot;

typedef struct {
    uint32_t offset;
    uint32_t size;
} AviIndex;

static FILE *g_avi;
static uint32_t g_avi_w, g_avi_h, g_avi_fps, g_avi_frames;
static long g_avi_riff_size_pos, g_avi_frames_pos, g_avi_strf_frames_pos, g_avi_movi_size_pos;
static long g_avi_movi_start;
static long g_avi_usec_pos, g_avi_scale_pos, g_avi_rate_pos;
static AviIndex *g_avi_index;
static uint32_t g_avi_index_cap;

static VidSlot g_ring[VID_RING];
static uint32_t g_ring_w, g_ring_h;
static int g_inited;
static int g_recording;
static int g_streaming;
static int g_stop;
static uint32_t g_frames;
static uint32_t g_dropped;
static char g_path[NX2_VID_PATH_MAX];
typedef struct {
    uint8_t *jpeg;
    uint32_t len;
} UsbJpeg;

static UsbJpeg g_usbq[VID_USB_Q];
static int g_usbq_head;
static int g_usbq_count;
static int g_stream_held;

#if defined(__SWITCH__)
static Mutex g_lock;
static Thread g_thread;
static void *g_stack;
static int g_thread_started;
#endif

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static int write_u32(FILE *fp, uint32_t v)
{
    uint8_t b[4];
    put_u32(b, v);
    return fwrite(b, 1, 4, fp) == 4 ? 0 : -1;
}

static int patch_u32(FILE *fp, long pos, uint32_t v)
{
    long cur = ftell(fp);
    if (fseek(fp, pos, SEEK_SET) != 0)
        return -1;
    if (write_u32(fp, v) != 0)
        return -1;
    return fseek(fp, cur, SEEK_SET);
}

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf jump;
} VidJpegErr;

static void vid_jpeg_error(j_common_ptr cinfo)
{
    VidJpegErr *err = (VidJpegErr *)cinfo->err;
    longjmp(err->jump, 1);
}

int nx2_vid_encode_jpeg(const uint8_t *rgba, uint32_t width, uint32_t height, int quality,
                        uint8_t **out, uint32_t *out_len)
{
    struct jpeg_compress_struct cinfo;
    VidJpegErr jerr;
    uint8_t *rgb = NULL;
    unsigned char *jpeg = NULL;
    unsigned long jpeg_len = 0;
    uint32_t y;

    if (!rgba || !out || !out_len || width == 0 || height == 0)
        return -1;
    *out = NULL;
    *out_len = 0;
    rgb = (uint8_t *)malloc((size_t)width * height * 3u);
    if (!rgb)
        return -1;
    for (y = 0; y < height; y++) {
        uint32_t x;
        const uint8_t *src = rgba + (size_t)y * width * 4u;
        uint8_t *dst = rgb + (size_t)y * width * 3u;
        for (x = 0; x < width; x++) {
            dst[x * 3 + 0] = src[x * 4 + 0];
            dst[x * 3 + 1] = src[x * 4 + 1];
            dst[x * 3 + 2] = src[x * 4 + 2];
        }
    }

    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = vid_jpeg_error;
    if (setjmp(jerr.jump)) {
        jpeg_destroy_compress(&cinfo);
        free(rgb);
        free(jpeg);
        return -1;
    }
    jpeg_create_compress(&cinfo);
    jpeg_mem_dest(&cinfo, &jpeg, &jpeg_len);
    cinfo.image_width = width;
    cinfo.image_height = height;
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality > 0 ? quality : NX2_VID_QUALITY, TRUE);
    jpeg_start_compress(&cinfo, TRUE);
    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW row = rgb + (size_t)cinfo.next_scanline * width * 3u;
        jpeg_write_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    free(rgb);
    if (!jpeg || jpeg_len == 0) {
        free(jpeg);
        return -1;
    }
    *out = jpeg;
    *out_len = (uint32_t)jpeg_len;
    return 0;
}

int nx2_vid_avi_begin(const char *path, uint32_t width, uint32_t height, uint32_t fps)
{
    uint8_t hdr[4];
    if (!path || width == 0 || height == 0 || fps == 0)
        return -1;
    if (g_avi)
        nx2_vid_avi_finish();
    g_avi = fopen(path, "wb+");
    if (!g_avi)
        return -1;
    g_avi_w = width;
    g_avi_h = height;
    g_avi_fps = fps;
    g_avi_frames = 0;
    g_avi_index_cap = 64;
    g_avi_index = (AviIndex *)calloc(g_avi_index_cap, sizeof(AviIndex));
    if (!g_avi_index) {
        fclose(g_avi);
        g_avi = NULL;
        return -1;
    }

    fwrite("RIFF", 1, 4, g_avi);
    g_avi_riff_size_pos = ftell(g_avi);
    write_u32(g_avi, 0);
    fwrite("AVI ", 1, 4, g_avi);

    fwrite("LIST", 1, 4, g_avi);
    write_u32(g_avi, 192);
    fwrite("hdrl", 1, 4, g_avi);

    fwrite("avih", 1, 4, g_avi);
    write_u32(g_avi, 56);
    g_avi_usec_pos = ftell(g_avi);
    write_u32(g_avi, 1000000u / fps);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0x10);
    g_avi_frames_pos = ftell(g_avi);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0);
    write_u32(g_avi, 1);
    write_u32(g_avi, 0);
    write_u32(g_avi, width);
    write_u32(g_avi, height);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0);

    fwrite("LIST", 1, 4, g_avi);
    write_u32(g_avi, 116);
    fwrite("strl", 1, 4, g_avi);
    fwrite("strh", 1, 4, g_avi);
    write_u32(g_avi, 56);
    fwrite("vids", 1, 4, g_avi);
    fwrite("MJPG", 1, 4, g_avi);
    write_u32(g_avi, 0);
    put_u16(hdr, 0);
    fwrite(hdr, 1, 2, g_avi);
    put_u16(hdr, 0);
    fwrite(hdr, 1, 2, g_avi);
    write_u32(g_avi, 0);
    g_avi_scale_pos = ftell(g_avi);
    write_u32(g_avi, 1);
    g_avi_rate_pos = ftell(g_avi);
    write_u32(g_avi, fps);
    write_u32(g_avi, 0);
    g_avi_strf_frames_pos = ftell(g_avi);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0);
    put_u16(hdr, 0);
    fwrite(hdr, 1, 2, g_avi);
    put_u16(hdr, 0);
    fwrite(hdr, 1, 2, g_avi);
    put_u16(hdr, (uint16_t)width);
    fwrite(hdr, 1, 2, g_avi);
    put_u16(hdr, (uint16_t)height);
    fwrite(hdr, 1, 2, g_avi);

    fwrite("strf", 1, 4, g_avi);
    write_u32(g_avi, 40);
    write_u32(g_avi, 40);
    write_u32(g_avi, width);
    write_u32(g_avi, height);
    put_u16(hdr, 1);
    fwrite(hdr, 1, 2, g_avi);
    put_u16(hdr, 24);
    fwrite(hdr, 1, 2, g_avi);
    fwrite("MJPG", 1, 4, g_avi);
    write_u32(g_avi, width * height * 3u);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0);
    write_u32(g_avi, 0);

    fwrite("LIST", 1, 4, g_avi);
    g_avi_movi_size_pos = ftell(g_avi);
    write_u32(g_avi, 0);
    fwrite("movi", 1, 4, g_avi);
    g_avi_movi_start = ftell(g_avi);
    return 0;
}

int nx2_vid_avi_append(const uint8_t *jpeg, uint32_t jpeg_len)
{
    uint32_t pad = jpeg_len & 1u;
    long chunk_pos;
    if (!g_avi || !jpeg || jpeg_len == 0)
        return -1;
    if (g_avi_frames >= g_avi_index_cap) {
        uint32_t ncap = g_avi_index_cap * 2u;
        AviIndex *n = (AviIndex *)realloc(g_avi_index, ncap * sizeof(AviIndex));
        if (!n)
            return -1;
        g_avi_index = n;
        g_avi_index_cap = ncap;
    }
    chunk_pos = ftell(g_avi);
    fwrite("00dc", 1, 4, g_avi);
    write_u32(g_avi, jpeg_len);
    if (fwrite(jpeg, 1, jpeg_len, g_avi) != jpeg_len)
        return -1;
    if (pad)
        fputc(0, g_avi);
    g_avi_index[g_avi_frames].offset = (uint32_t)(chunk_pos - g_avi_movi_start + 4);
    g_avi_index[g_avi_frames].size = jpeg_len;
    g_avi_frames++;
    return 0;
}

uint32_t nx2_vid_cfr_frames(uint64_t elapsed_ns, uint32_t fps)
{
    uint64_t n;
    if (fps == 0)
        return 0;
    n = (elapsed_ns * (uint64_t)fps + 500000000ull) / 1000000000ull;
    if (n == 0)
        n = 1;
    if (n > 0xffffffffull)
        n = 0xffffffffull;
    return (uint32_t)n;
}

int nx2_vid_avi_set_timing(uint32_t frames, uint64_t elapsed_ns)
{
    uint32_t usec;
    uint32_t rate;
    if (!g_avi || frames == 0 || elapsed_ns == 0)
        return -1;
    usec = (uint32_t)((elapsed_ns / 1000ull) / frames);
    if (usec == 0)
        usec = 1;
    rate = (uint32_t)((frames * 1000000000ull + elapsed_ns / 2ull) / elapsed_ns);
    if (rate == 0)
        rate = 1;
    if (patch_u32(g_avi, g_avi_usec_pos, usec) != 0)
        return -1;
    if (patch_u32(g_avi, g_avi_scale_pos, 1) != 0)
        return -1;
    if (patch_u32(g_avi, g_avi_rate_pos, rate) != 0)
        return -1;
    g_avi_fps = rate;
    return 0;
}

int nx2_vid_avi_finish(void)
{
    long end;
    uint32_t i;
    uint32_t movi_size;
    if (!g_avi)
        return -1;
    fwrite("idx1", 1, 4, g_avi);
    write_u32(g_avi, g_avi_frames * 16u);
    for (i = 0; i < g_avi_frames; i++) {
        fwrite("00dc", 1, 4, g_avi);
        write_u32(g_avi, 0x10);
        write_u32(g_avi, g_avi_index[i].offset);
        write_u32(g_avi, g_avi_index[i].size);
    }
    end = ftell(g_avi);
    movi_size = (uint32_t)((end - (long)(g_avi_frames * 16u) - 8) - (g_avi_movi_size_pos + 4));
    patch_u32(g_avi, g_avi_riff_size_pos, (uint32_t)(end - 8));
    patch_u32(g_avi, g_avi_frames_pos, g_avi_frames);
    patch_u32(g_avi, g_avi_strf_frames_pos, g_avi_frames);
    patch_u32(g_avi, g_avi_movi_size_pos, movi_size);
    fclose(g_avi);
    g_avi = NULL;
    free(g_avi_index);
    g_avi_index = NULL;
    return 0;
}

static void usbq_clear_locked(void)
{
    int i;
    for (i = 0; i < VID_USB_Q; i++) {
        free(g_usbq[i].jpeg);
        g_usbq[i].jpeg = NULL;
        g_usbq[i].len = 0;
    }
    g_usbq_head = 0;
    g_usbq_count = 0;
    g_stream_held = 0;
}

static int usbq_push_locked(uint8_t *jpeg, uint32_t jpeg_len)
{
    int slot;
    if (!jpeg || jpeg_len == 0)
        return -1;
    if (g_usbq_count >= VID_USB_Q) {
        g_dropped++;
        return 1;
    }
    slot = (g_usbq_head + g_usbq_count) % VID_USB_Q;
    g_usbq[slot].jpeg = jpeg;
    g_usbq[slot].len = jpeg_len;
    g_usbq_count++;
    return 0;
}

static void lock_vid(void)
{
#if defined(__SWITCH__)
    mutexLock(&g_lock);
#endif
}

static void unlock_vid(void)
{
#if defined(__SWITCH__)
    mutexUnlock(&g_lock);
#endif
}

static void process_slot(VidSlot *slot)
{
    uint8_t *jpeg = NULL;
    uint32_t jpeg_len = 0;
    uint8_t *rgba = NULL;
    int format;
    if (!slot->filled)
        return;
    lock_vid();
    format = slot->format;
    unlock_vid();
    rgba = slot->rgba;
    if (format == NX2_CAP_FMT_BGRA8) {
        uint32_t i;
        uint32_t pixels = g_ring_w * g_ring_h;
        rgba = (uint8_t *)malloc(slot->bytes);
        if (!rgba) {
            lock_vid();
            slot->filled = 0;
            unlock_vid();
            return;
        }
        for (i = 0; i < pixels; i++) {
            rgba[i * 4u + 0] = slot->rgba[i * 4u + 2];
            rgba[i * 4u + 1] = slot->rgba[i * 4u + 1];
            rgba[i * 4u + 2] = slot->rgba[i * 4u + 0];
            rgba[i * 4u + 3] = slot->rgba[i * 4u + 3];
        }
    }
    if (nx2_vid_encode_jpeg(rgba, g_ring_w, g_ring_h, NX2_VID_QUALITY, &jpeg, &jpeg_len) !=
        0) {
        if (rgba != slot->rgba)
            free(rgba);
        lock_vid();
        slot->filled = 0;
        unlock_vid();
        return;
    }
    if (rgba != slot->rgba)
        free(rgba);
    lock_vid();
    if (g_recording || g_streaming) {
        if (usbq_push_locked(jpeg, jpeg_len) == 0) {
            jpeg = NULL;
            if (g_recording) {
                g_frames++;
                if (g_frames >= NX2_VID_MAX_FRAMES)
                    g_recording = 0;
            }
        }
    }
    slot->filled = 0;
    unlock_vid();
    free(jpeg);
}

#if defined(__SWITCH__)
static void vid_thread_main(void *arg)
{
    (void)arg;
    while (!g_stop) {
        int i;
        int worked = 0;
        for (i = 0; i < VID_RING; i++) {
            int filled;
            lock_vid();
            filled = g_ring[i].filled;
            unlock_vid();
            if (filled) {
                process_slot(&g_ring[i]);
                worked = 1;
            }
        }
        if (!worked)
            svcSleepThread(2000000ull);
    }
    {
        int i;
        for (i = 0; i < VID_RING; i++)
            process_slot(&g_ring[i]);
    }
}
#endif

int nx2_vid_init(uint32_t width, uint32_t height)
{
    int i;
    if (width == 0 || height == 0)
        return -1;
    nx2_vid_shutdown();
    g_ring_w = width;
    g_ring_h = height;
    for (i = 0; i < VID_RING; i++) {
        g_ring[i].bytes = width * height * 4u;
        g_ring[i].rgba = (uint8_t *)malloc(g_ring[i].bytes);
        g_ring[i].filled = 0;
        g_ring[i].format = NX2_CAP_FMT_RGBA8;
        if (!g_ring[i].rgba)
            return -1;
    }
    g_inited = 1;
    g_stop = 0;
#if defined(__SWITCH__)
    mutexInit(&g_lock);
    g_stack = memalign(0x1000, VID_STACK_SIZE);
    if (!g_stack)
        return -1;
    if (R_FAILED(threadCreate(&g_thread, vid_thread_main, NULL, g_stack, VID_STACK_SIZE, 0x2C, -2)))
        return -1;
    if (R_FAILED(threadStart(&g_thread)))
        return -1;
    g_thread_started = 1;
#endif
    return 0;
}

void nx2_vid_shutdown(void)
{
    int i;
    g_stop = 1;
#if defined(__SWITCH__)
    if (g_thread_started) {
        threadWaitForExit(&g_thread);
        threadClose(&g_thread);
        g_thread_started = 0;
    }
    free(g_stack);
    g_stack = NULL;
#endif
    if (g_avi)
        nx2_vid_avi_finish();
    g_recording = 0;
    g_streaming = 0;
    for (i = 0; i < VID_RING; i++) {
        free(g_ring[i].rgba);
        g_ring[i].rgba = NULL;
        g_ring[i].filled = 0;
    }
    usbq_clear_locked();
    g_inited = 0;
}

int nx2_vid_record_start(void)
{
    if (!g_inited || g_recording)
        return -1;
    lock_vid();
    g_frames = 0;
    g_dropped = 0;
    g_recording = 1;
    snprintf(g_path, sizeof(g_path), "%s", NX2_VID_USB_PATH);
    unlock_vid();
    return 0;
}

int nx2_vid_record_stop(nx2_vid_status *status)
{
    if (!g_recording) {
        if (status)
            nx2_vid_get_status(status);
        return g_path[0] ? 0 : -1;
    }
#if !defined(__SWITCH__)
    {
        int i;
        for (i = 0; i < VID_RING; i++)
            process_slot(&g_ring[i]);
    }
#else
    {
        int spins;
        for (spins = 0; spins < 250; spins++) {
            int i;
            int busy = 0;
            lock_vid();
            for (i = 0; i < VID_RING; i++) {
                if (g_ring[i].filled)
                    busy = 1;
            }
            unlock_vid();
            if (!busy)
                break;
            svcSleepThread(2000000ull);
        }
    }
#endif
    lock_vid();
    g_recording = 0;
    unlock_vid();
    if (status)
        nx2_vid_get_status(status);
    return 0;
}

int nx2_vid_stream_start(void)
{
    if (!g_inited)
        return -1;
    lock_vid();
    g_streaming = 1;
    unlock_vid();
    return 0;
}

int nx2_vid_stream_stop(void)
{
    lock_vid();
    g_streaming = 0;
    if (!g_recording)
        usbq_clear_locked();
    else
        g_stream_held = 0;
    unlock_vid();
    return 0;
}

int nx2_vid_active(void)
{
    return g_recording || g_streaming;
}

int nx2_vid_can_accept(void)
{
    int i;
    int free_slot = 0;
    if (!g_inited || !nx2_vid_active())
        return 0;
    lock_vid();
    for (i = 0; i < VID_RING; i++) {
        if (!g_ring[i].filled)
            free_slot = 1;
    }
    unlock_vid();
    return free_slot;
}

int nx2_vid_submit_frame(const uint8_t *pixels, uint32_t width, uint32_t height,
                         uint32_t pitch, int format)
{
    int i;
    uint32_t y;
    uint32_t row_bytes;
    if (!g_inited || !nx2_vid_active() || !pixels)
        return -1;
    if (width != g_ring_w || height != g_ring_h)
        return -1;
    if (format != NX2_CAP_FMT_RGBA8 && format != NX2_CAP_FMT_BGRA8)
        return -1;
    row_bytes = width * 4u;
    if (pitch == 0)
        pitch = row_bytes;
    if (pitch < row_bytes)
        return -1;
    lock_vid();
    for (i = 0; i < VID_RING; i++) {
        if (!g_ring[i].filled) {
            if (pitch == row_bytes) {
                memcpy(g_ring[i].rgba, pixels, g_ring[i].bytes);
            } else {
                for (y = 0; y < height; y++)
                    memcpy(g_ring[i].rgba + (size_t)y * row_bytes,
                           pixels + (size_t)y * pitch, row_bytes);
            }
            g_ring[i].format = format;
            g_ring[i].filled = 1;
            unlock_vid();
#if !defined(__SWITCH__)
            process_slot(&g_ring[i]);
#endif
            return 0;
        }
    }
    g_dropped++;
    unlock_vid();
    return 1;
}

int nx2_vid_submit_rgba(const uint8_t *rgba, uint32_t width, uint32_t height)
{
    return nx2_vid_submit_frame(rgba, width, height, width * 4u, NX2_CAP_FMT_RGBA8);
}

int nx2_vid_take_stream_jpeg(const uint8_t **jpeg, uint32_t *jpeg_len, uint32_t *width,
                             uint32_t *height)
{
    if (!jpeg || !jpeg_len)
        return 0;
    lock_vid();
    if (g_stream_held || g_usbq_count <= 0 || !g_usbq[g_usbq_head].jpeg) {
        unlock_vid();
        return 0;
    }
    *jpeg = g_usbq[g_usbq_head].jpeg;
    *jpeg_len = g_usbq[g_usbq_head].len;
    if (width)
        *width = g_ring_w;
    if (height)
        *height = g_ring_h;
    g_stream_held = 1;
    unlock_vid();
    return 1;
}

void nx2_vid_release_stream_jpeg(void)
{
    lock_vid();
    if (g_stream_held && g_usbq_count > 0) {
        free(g_usbq[g_usbq_head].jpeg);
        g_usbq[g_usbq_head].jpeg = NULL;
        g_usbq[g_usbq_head].len = 0;
        g_usbq_head = (g_usbq_head + 1) % VID_USB_Q;
        g_usbq_count--;
    }
    g_stream_held = 0;
    unlock_vid();
}

void nx2_vid_get_status(nx2_vid_status *status)
{
    if (!status)
        return;
    memset(status, 0, sizeof(*status));
    lock_vid();
    status->recording = g_recording;
    status->streaming = g_streaming;
    status->frames = g_frames;
    status->dropped = g_dropped;
    status->width = g_ring_w;
    status->height = g_ring_h;
    snprintf(status->path, sizeof(status->path), "%s", g_path);
    unlock_vid();
}
