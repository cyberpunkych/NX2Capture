#include "nx2/usb_proto.h"

#include <string.h>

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

static void put_u64(uint8_t *p, uint64_t v)
{
    put_u32(p, (uint32_t)v);
    put_u32(p + 4, (uint32_t)(v >> 32));
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t get_u64(const uint8_t *p)
{
    return (uint64_t)get_u32(p) | ((uint64_t)get_u32(p + 4) << 32);
}

static void put_f32(uint8_t *p, float v)
{
    uint32_t u;
    memcpy(&u, &v, sizeof(u));
    put_u32(p, u);
}

static float get_f32(const uint8_t *p)
{
    uint32_t u = get_u32(p);
    float v;
    memcpy(&v, &u, sizeof(v));
    return v;
}

int nx2_usb_hdr_pack(const nx2_usb_hdr *hdr, uint8_t out[NX2_USB_HDR_SIZE])
{
    if (!hdr || !out)
        return -1;
    out[0] = NX2_USB_MAGIC0;
    out[1] = NX2_USB_MAGIC1;
    out[2] = NX2_USB_MAGIC2;
    out[3] = NX2_USB_MAGIC3;
    put_u16(out + 4, hdr->version);
    put_u16(out + 6, hdr->type);
    put_u32(out + 8, hdr->seq);
    put_u32(out + 12, hdr->payload_len);
    put_u32(out + 16, hdr->flags);
    return 0;
}

int nx2_usb_hdr_unpack(const uint8_t in[NX2_USB_HDR_SIZE], nx2_usb_hdr *hdr)
{
    if (!in || !hdr)
        return -1;
    if (in[0] != NX2_USB_MAGIC0 || in[1] != NX2_USB_MAGIC1 || in[2] != NX2_USB_MAGIC2 ||
        in[3] != NX2_USB_MAGIC3)
        return -1;
    hdr->version = get_u16(in + 4);
    hdr->type = get_u16(in + 6);
    hdr->seq = get_u32(in + 8);
    hdr->payload_len = get_u32(in + 12);
    hdr->flags = get_u32(in + 16);
    if (hdr->version != NX2_USB_VERSION)
        return -1;
    if (hdr->payload_len > NX2_USB_MAX_PAYLOAD)
        return -1;
    return 0;
}

int nx2_usb_hello_pack(const nx2_usb_hello *hello, uint8_t *out, size_t out_len)
{
    if (!hello || !out || out_len < 40)
        return -1;
    put_u16(out + 0, hello->proto_version);
    put_u16(out + 2, hello->width);
    put_u16(out + 4, hello->height);
    put_u16(out + 6, hello->flags);
    memset(out + 8, 0, 32);
    memcpy(out + 8, hello->name, 31);
    return 40;
}

int nx2_usb_hello_unpack(const uint8_t *in, size_t in_len, nx2_usb_hello *hello)
{
    if (!in || !hello || in_len < 40)
        return -1;
    memset(hello, 0, sizeof(*hello));
    hello->proto_version = get_u16(in + 0);
    hello->width = get_u16(in + 2);
    hello->height = get_u16(in + 4);
    hello->flags = get_u16(in + 6);
    memcpy(hello->name, in + 8, 31);
    hello->name[31] = '\0';
    return 0;
}

int nx2_usb_shot_info_pack(const nx2_usb_shot_info *info, uint8_t *out, size_t out_len)
{
    if (!info || !out || out_len < 16)
        return -1;
    put_u32(out + 0, info->width);
    put_u32(out + 4, info->height);
    put_u32(out + 8, info->format);
    put_u32(out + 12, info->nbytes);
    return 16;
}

int nx2_usb_shot_info_unpack(const uint8_t *in, size_t in_len, nx2_usb_shot_info *info)
{
    if (!in || !info || in_len < 16)
        return -1;
    info->width = get_u32(in + 0);
    info->height = get_u32(in + 4);
    info->format = get_u32(in + 8);
    info->nbytes = get_u32(in + 12);
    return 0;
}

int nx2_usb_telem_pack(const nx2_usb_telem *telem, uint8_t *out, size_t out_len)
{
    if (!telem || !out || out_len < 36)
        return -1;
    put_u64(out + 0, telem->frame_count);
    put_f32(out + 8, telem->instant_fps);
    put_f32(out + 12, telem->average_fps);
    put_f32(out + 16, telem->frame_time_ms);
    put_f32(out + 20, telem->cpu_prepare_ms);
    put_f32(out + 24, telem->gpu_time_ms);
    put_u32(out + 28, telem->gpu_available);
    put_u32(out + 32, 0);
    return 36;
}

int nx2_usb_telem_unpack(const uint8_t *in, size_t in_len, nx2_usb_telem *telem)
{
    if (!in || !telem || in_len < 36)
        return -1;
    telem->frame_count = get_u64(in + 0);
    telem->instant_fps = get_f32(in + 8);
    telem->average_fps = get_f32(in + 12);
    telem->frame_time_ms = get_f32(in + 16);
    telem->cpu_prepare_ms = get_f32(in + 20);
    telem->gpu_time_ms = get_f32(in + 24);
    telem->gpu_available = get_u32(in + 28);
    return 0;
}

int nx2_usb_error_pack(const nx2_usb_error *err, uint8_t *out, size_t out_len)
{
    if (!err || !out || out_len < 100)
        return -1;
    put_u32(out, err->code);
    memset(out + 4, 0, 96);
    memcpy(out + 4, err->message, 95);
    return 100;
}

int nx2_usb_error_unpack(const uint8_t *in, size_t in_len, nx2_usb_error *err)
{
    if (!in || !err || in_len < 100)
        return -1;
    memset(err, 0, sizeof(*err));
    err->code = get_u32(in);
    memcpy(err->message, in + 4, 95);
    err->message[95] = '\0';
    return 0;
}

int nx2_usb_clip_pack(const nx2_usb_clip *clip, uint8_t *out, size_t out_len)
{
    if (!clip || !out || out_len < 156)
        return -1;
    put_u32(out + 0, clip->recording);
    put_u32(out + 4, clip->streaming);
    put_u32(out + 8, clip->frames);
    put_u32(out + 12, clip->dropped);
    put_u32(out + 16, clip->width);
    put_u32(out + 20, clip->height);
    put_u32(out + 24, clip->nbytes);
    memset(out + 28, 0, 128);
    memcpy(out + 28, clip->path, 127);
    return 156;
}

int nx2_usb_clip_unpack(const uint8_t *in, size_t in_len, nx2_usb_clip *clip)
{
    if (!in || !clip || in_len < 156)
        return -1;
    memset(clip, 0, sizeof(*clip));
    clip->recording = get_u32(in + 0);
    clip->streaming = get_u32(in + 4);
    clip->frames = get_u32(in + 8);
    clip->dropped = get_u32(in + 12);
    clip->width = get_u32(in + 16);
    clip->height = get_u32(in + 20);
    clip->nbytes = get_u32(in + 24);
    memcpy(clip->path, in + 28, 127);
    clip->path[127] = '\0';
    return 0;
}

int nx2_usb_stream_frame_pack(const nx2_usb_stream_frame *frame, uint8_t *out, size_t out_len)
{
    if (!frame || !out || out_len < 12)
        return -1;
    put_u32(out + 0, frame->width);
    put_u32(out + 4, frame->height);
    put_u32(out + 8, frame->nbytes);
    return 12;
}

int nx2_usb_stream_frame_unpack(const uint8_t *in, size_t in_len, nx2_usb_stream_frame *frame)
{
    if (!in || !frame || in_len < 12)
        return -1;
    frame->width = get_u32(in + 0);
    frame->height = get_u32(in + 4);
    frame->nbytes = get_u32(in + 8);
    return 0;
}

const char *nx2_usb_offline_message(void)
{
    return "NX2Capture USB device not found. Start NX2Capture-Vulkan on the "
           "console and connect the USB cable.";
}
