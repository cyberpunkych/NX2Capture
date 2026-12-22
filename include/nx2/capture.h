/**
 * @file capture.h
 * @brief Screenshot frames, PNG/raw save, and a procedural pattern check.
 *
 * Capture is in-process. Files go under sdmc:/switch/nx2-capture/screenshots/.
 * A host build of this library is not Switch 2 hardware verification.
 */
#ifndef NX2_CAPTURE_H
#define NX2_CAPTURE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NX2_CAP_SCREENSHOT_DIR "sdmc:/switch/nx2-capture/screenshots"
#define NX2_CAP_PATH_MAX 384

typedef enum nx2_cap_status {
    NX2_CAP_OK = 0,
    NX2_CAP_PENDING = 1,
    NX2_CAP_BUSY = 2,
    NX2_CAP_UNAVAILABLE = 3,
    NX2_CAP_BAD_ARG = 4,
    NX2_CAP_IO = 5,
    NX2_CAP_UNSUPPORTED_FORMAT = 6,
    NX2_CAP_DEVICE = 7
} nx2_cap_status;

typedef enum nx2_cap_format {
    NX2_CAP_FMT_RGBA8 = 1,
    NX2_CAP_FMT_BGRA8 = 2
} nx2_cap_format;

typedef struct nx2_cap_frame {
    uint32_t width;
    uint32_t height;
    uint32_t pitch; /**< Bytes per row. 0 means width * 4. */
    nx2_cap_format format;
    uint64_t timestamp_ns;
    const uint8_t *pixels;
    uint32_t pixels_bytes;
} nx2_cap_frame;

typedef struct nx2_cap_config {
    int32_t save_png;       /**< Default 1. */
    int32_t save_raw;       /**< Default 0. Writes tightly packed RGBA8. */
    int32_t auto_on_error;  /**< Default 0. */
    char dir[NX2_CAP_PATH_MAX];
} nx2_cap_config;

typedef struct nx2_cap_request {
    int32_t pending;
    int32_t save_raw; /**< Override for this request. Negative uses config. */
    uint32_t serial;
} nx2_cap_request;

void nx2_cap_config_defaults(nx2_cap_config *cfg);

/** Create sdmc:/switch, nx2-capture, and screenshots. 0 on success. */
int nx2_cap_ensure_dirs(const char *dir);

void nx2_cap_request_init(nx2_cap_request *req);
/** API or button request. Returns NX2_CAP_BUSY if a request is already pending. */
nx2_cap_status nx2_cap_request_manual(nx2_cap_request *req);
nx2_cap_status nx2_cap_request_api(nx2_cap_request *req);
/** If auto_on_error is set, queue a capture. Rate limiting is the caller's job. */
nx2_cap_status nx2_cap_request_on_error(nx2_cap_request *req, const nx2_cap_config *cfg);

uint32_t nx2_cap_frame_pitch(const nx2_cap_frame *frame);
int nx2_cap_convert_rgba(const nx2_cap_frame *frame, uint8_t *dst, uint32_t dst_bytes);

/** Write PNG and optional raw RGBA using cfg. stem is a filename without extension. */
nx2_cap_status nx2_cap_save(const nx2_cap_config *cfg, const nx2_cap_frame *frame,
                            const char *stem, char *png_path, char *raw_path);

nx2_cap_status nx2_cap_write_png(const char *path, uint32_t width, uint32_t height,
                                 const uint8_t *rgba, uint32_t pitch);
/** Encode PNG into a malloc'd buffer. Caller frees `*out`. */
nx2_cap_status nx2_cap_encode_png(uint32_t width, uint32_t height, const uint8_t *rgba,
                                  uint32_t pitch, uint8_t **out, uint32_t *out_len);
nx2_cap_status nx2_cap_write_raw_rgba(const char *path, uint32_t width, uint32_t height,
                                      const uint8_t *rgba, uint32_t pitch);

/** Fill tightly packed or pitched RGBA8 with a known pattern. */
void nx2_cap_fill_pattern(uint8_t *rgba, uint32_t width, uint32_t height, uint32_t pitch);

/** Return 0 if every pixel matches the procedural pattern. */
int nx2_cap_check_pattern(const uint8_t *rgba, uint32_t width, uint32_t height, uint32_t pitch);

/** Decode a PNG written by this library. dst must hold width*height*4. Host/test helper. */
int nx2_cap_read_png_rgba(const char *path, uint32_t *width, uint32_t *height, uint8_t *dst,
                          uint32_t dst_bytes);

#ifdef __cplusplus
}
#endif

#endif /* NX2_CAPTURE_H */
