/**
 * @file usb_proto.h
 * @brief NX2Capture USB packet format. Original protocol, not SysDVR/OunceDVR.
 *
 * Host and device share this header. A host build is not hardware USB
 * verification.
 */
#ifndef NX2_USB_PROTO_H
#define NX2_USB_PROTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NX2_USB_MAGIC0 'N'
#define NX2_USB_MAGIC1 'X'
#define NX2_USB_MAGIC2 '2'
#define NX2_USB_MAGIC3 'U'
#define NX2_USB_VERSION 1u
#define NX2_USB_HDR_SIZE 20u
#define NX2_USB_MAX_PAYLOAD (8u * 1024u * 1024u)

/** Nintendo VID used by libnx usbComms, with a distinct NX2Capture PID. */
#define NX2_USB_VID 0x057Eu
#define NX2_USB_PID 0x4E58u

enum nx2_usb_type {
    NX2_USB_HELLO_REQ = 1,
    NX2_USB_HELLO_RSP = 2,
    NX2_USB_SCREENSHOT_REQ = 3,
    NX2_USB_SCREENSHOT_RSP = 4,
    NX2_USB_TELEMETRY_START = 5,
    NX2_USB_TELEMETRY_STOP = 6,
    NX2_USB_TELEMETRY_SAMPLE = 7,
    NX2_USB_ERROR = 8,
    NX2_USB_PING = 9,
    NX2_USB_PONG = 10,
    NX2_USB_RECORD_START = 11,
    NX2_USB_RECORD_STOP = 12,
    NX2_USB_CLIP_SAVE = 13,
    NX2_USB_CLIP_STATUS = 14,
    NX2_USB_CLIP_PULL = 15,
    NX2_USB_CLIP_DATA = 16,
    NX2_USB_STREAM_START = 17,
    NX2_USB_STREAM_STOP = 18,
    NX2_USB_STREAM_FRAME = 19,
    NX2_USB_LOG_PULL = 20,
    NX2_USB_LOG_DATA = 21
};

enum nx2_usb_shot_fmt {
    NX2_USB_SHOT_PNG = 0,
    NX2_USB_SHOT_RGBA = 1
};

enum nx2_usb_err {
    NX2_USB_OK = 0,
    NX2_USB_ERR_OFFLINE = 1,
    NX2_USB_ERR_BUSY = 2,
    NX2_USB_ERR_CAPTURE = 3,
    NX2_USB_ERR_BAD_REQUEST = 4,
    NX2_USB_ERR_IO = 5,
    NX2_USB_ERR_PROTO = 6
};

typedef struct nx2_usb_hdr {
    uint16_t version;
    uint16_t type;
    uint32_t seq;
    uint32_t payload_len;
    uint32_t flags;
} nx2_usb_hdr;

typedef struct nx2_usb_hello {
    uint16_t proto_version;
    uint16_t width;
    uint16_t height;
    uint16_t flags;
    char name[32];
} nx2_usb_hello;

typedef struct nx2_usb_shot_info {
    uint32_t width;
    uint32_t height;
    uint32_t format; /**< nx2_usb_shot_fmt */
    uint32_t nbytes;
} nx2_usb_shot_info;

typedef struct nx2_usb_telem {
    uint64_t frame_count;
    float instant_fps;
    float average_fps;
    float frame_time_ms;
    float cpu_prepare_ms;
    float gpu_time_ms;
    uint32_t gpu_available;
} nx2_usb_telem;

typedef struct nx2_usb_error {
    uint32_t code;
    char message[96];
} nx2_usb_error;

typedef struct nx2_usb_clip {
    uint32_t recording;
    uint32_t streaming;
    uint32_t frames;
    uint32_t dropped;
    uint32_t width;
    uint32_t height;
    uint32_t nbytes;
    char path[128];
} nx2_usb_clip;

typedef struct nx2_usb_stream_frame {
    uint32_t width;
    uint32_t height;
    uint32_t nbytes;
} nx2_usb_stream_frame;

int nx2_usb_hdr_pack(const nx2_usb_hdr *hdr, uint8_t out[NX2_USB_HDR_SIZE]);
int nx2_usb_hdr_unpack(const uint8_t in[NX2_USB_HDR_SIZE], nx2_usb_hdr *hdr);

int nx2_usb_hello_pack(const nx2_usb_hello *hello, uint8_t *out, size_t out_len);
int nx2_usb_hello_unpack(const uint8_t *in, size_t in_len, nx2_usb_hello *hello);

int nx2_usb_shot_info_pack(const nx2_usb_shot_info *info, uint8_t *out, size_t out_len);
int nx2_usb_shot_info_unpack(const uint8_t *in, size_t in_len, nx2_usb_shot_info *info);

int nx2_usb_telem_pack(const nx2_usb_telem *telem, uint8_t *out, size_t out_len);
int nx2_usb_telem_unpack(const uint8_t *in, size_t in_len, nx2_usb_telem *telem);

int nx2_usb_error_pack(const nx2_usb_error *err, uint8_t *out, size_t out_len);
int nx2_usb_error_unpack(const uint8_t *in, size_t in_len, nx2_usb_error *err);

int nx2_usb_clip_pack(const nx2_usb_clip *clip, uint8_t *out, size_t out_len);
int nx2_usb_clip_unpack(const uint8_t *in, size_t in_len, nx2_usb_clip *clip);

int nx2_usb_stream_frame_pack(const nx2_usb_stream_frame *frame, uint8_t *out, size_t out_len);
int nx2_usb_stream_frame_unpack(const uint8_t *in, size_t in_len, nx2_usb_stream_frame *frame);

const char *nx2_usb_offline_message(void);

#ifdef __cplusplus
}
#endif

#endif /* NX2_USB_PROTO_H */
