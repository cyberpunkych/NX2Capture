/**
 * @file video.h
 * @brief Bounded async MJPEG recording and stream frames.
 *
 * No public Switch 2 hardware encoder is available to a normal NRO, so
 * this path encodes JPEG on a worker. The normal clip path sends those
 * frames over USB; the Linux client writes the AVI. A host build is not
 * hardware verification.
 */
#ifndef NX2_VIDEO_H
#define NX2_VIDEO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NX2_VID_USB_PATH "usb"
#define NX2_VID_FPS 30u
#define NX2_VID_MAX_FRAMES 1800u
#define NX2_VID_QUALITY 70
#define NX2_VID_PATH_MAX 384

typedef struct nx2_vid_status {
    int32_t recording;
    int32_t streaming;
    uint32_t frames;
    uint32_t dropped;
    uint32_t width;
    uint32_t height;
    char path[NX2_VID_PATH_MAX];
} nx2_vid_status;

int nx2_vid_encode_jpeg(const uint8_t *rgba, uint32_t width, uint32_t height,
                        int quality, uint8_t **out, uint32_t *out_len);

int nx2_vid_avi_begin(const char *path, uint32_t width, uint32_t height, uint32_t fps);
int nx2_vid_avi_append(const uint8_t *jpeg, uint32_t jpeg_len);
/** Stamp the open clip from real capture time. Call before finish. */
int nx2_vid_avi_set_timing(uint32_t frames, uint64_t elapsed_ns);
/** Frames needed so frames/fps matches elapsed capture time. At least 1. */
uint32_t nx2_vid_cfr_frames(uint64_t elapsed_ns, uint32_t fps);
int nx2_vid_avi_finish(void);

int nx2_vid_init(uint32_t width, uint32_t height);
void nx2_vid_shutdown(void);

int nx2_vid_record_start(void);
int nx2_vid_record_stop(nx2_vid_status *status);
int nx2_vid_stream_start(void);
int nx2_vid_stream_stop(void);
int nx2_vid_active(void);
/** 1 if a ring slot is free. Capture can skip readback when this is 0. */
int nx2_vid_can_accept(void);

/** Copy a frame into the worker ring. 0 accepted, 1 dropped, -1 inactive. */
int nx2_vid_submit_rgba(const uint8_t *rgba, uint32_t width, uint32_t height);
/**
 * Copy packed or pitched RGBA/BGRA into the worker ring. Convert and JPEG
 * run on the worker. format is NX2_CAP_FMT_RGBA8 or NX2_CAP_FMT_BGRA8.
 */
int nx2_vid_submit_frame(const uint8_t *pixels, uint32_t width, uint32_t height,
                         uint32_t pitch, int format);

/** 1 if a stream JPEG is ready. Caller must not free `*jpeg`. */
int nx2_vid_take_stream_jpeg(const uint8_t **jpeg, uint32_t *jpeg_len, uint32_t *width,
                             uint32_t *height);
void nx2_vid_release_stream_jpeg(void);

void nx2_vid_get_status(nx2_vid_status *status);

#ifdef __cplusplus
}
#endif

#endif /* NX2_VIDEO_H */
