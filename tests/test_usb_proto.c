#include "nx2/usb_proto.h"

#include <stdio.h>
#include <string.h>
#include <stdint.h>

static int g_fails;

static void expect_true(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_fails++;
    }
}

int main(void)
{
    nx2_usb_hdr hdr, hdr2;
    nx2_usb_hello hello, hello2;
    nx2_usb_telem telem, telem2;
    nx2_usb_error err, err2;
    nx2_usb_shot_info info, info2;
    uint8_t raw[NX2_USB_HDR_SIZE];
    uint8_t payload[128];
    int n;

    memset(&hdr, 0, sizeof(hdr));
    hdr.version = NX2_USB_VERSION;
    hdr.type = NX2_USB_HELLO_REQ;
    hdr.seq = 7;
    hdr.payload_len = 0;
    expect_true(nx2_usb_hdr_pack(&hdr, raw) == 0, "hdr pack");
    expect_true(nx2_usb_hdr_unpack(raw, &hdr2) == 0, "hdr unpack");
    expect_true(hdr2.type == NX2_USB_HELLO_REQ && hdr2.seq == 7, "hdr fields");
    raw[0] = 'X';
    expect_true(nx2_usb_hdr_unpack(raw, &hdr2) != 0, "bad magic");

    memset(&hello, 0, sizeof(hello));
    hello.proto_version = 1;
    hello.width = 1280;
    hello.height = 720;
    memcpy(hello.name, "NX2Capture-Vulkan", 17);
    n = nx2_usb_hello_pack(&hello, payload, sizeof(payload));
    expect_true(n == 40, "hello pack");
    expect_true(nx2_usb_hello_unpack(payload, (size_t)n, &hello2) == 0, "hello unpack");
    expect_true(hello2.width == 1280 && hello2.height == 720, "hello size");
    expect_true(strcmp(hello2.name, "NX2Capture-Vulkan") == 0, "hello name");

    memset(&telem, 0, sizeof(telem));
    telem.frame_count = 120;
    telem.instant_fps = 60.0f;
    telem.average_fps = 60.0f;
    telem.frame_time_ms = 16.67f;
    telem.gpu_available = 1;
    telem.gpu_time_ms = 0.20f;
    n = nx2_usb_telem_pack(&telem, payload, sizeof(payload));
    expect_true(n == 36, "telem pack");
    expect_true(nx2_usb_telem_unpack(payload, (size_t)n, &telem2) == 0, "telem unpack");
    expect_true(telem2.frame_count == 120, "telem frames");
    expect_true(telem2.instant_fps > 59.0f && telem2.instant_fps < 61.0f, "telem fps");

    memset(&err, 0, sizeof(err));
    err.code = NX2_USB_ERR_OFFLINE;
    memcpy(err.message, "offline", 7);
    n = nx2_usb_error_pack(&err, payload, sizeof(payload));
    expect_true(n == 100, "error pack");
    expect_true(nx2_usb_error_unpack(payload, (size_t)n, &err2) == 0, "error unpack");
    expect_true(err2.code == NX2_USB_ERR_OFFLINE, "error code");

    memset(&info, 0, sizeof(info));
    info.width = 1280;
    info.height = 720;
    info.format = NX2_USB_SHOT_PNG;
    info.nbytes = 1234;
    n = nx2_usb_shot_info_pack(&info, payload, sizeof(payload));
    expect_true(n == 16, "shot pack");
    expect_true(nx2_usb_shot_info_unpack(payload, (size_t)n, &info2) == 0, "shot unpack");
    expect_true(info2.nbytes == 1234 && info2.format == NX2_USB_SHOT_PNG, "shot fields");

    {
        nx2_usb_clip clip, clip2;
        nx2_usb_stream_frame frame, frame2;
        uint8_t clip_raw[156];
        uint8_t frame_raw[12];
        memset(&clip, 0, sizeof(clip));
        clip.recording = 1;
        clip.frames = 12;
        clip.dropped = 2;
        clip.width = 1280;
        clip.height = 720;
        clip.nbytes = 4096;
        memcpy(clip.path, "usb", 3);
        n = nx2_usb_clip_pack(&clip, clip_raw, sizeof(clip_raw));
        expect_true(n == 156, "clip pack");
        expect_true(nx2_usb_clip_unpack(clip_raw, (size_t)n, &clip2) == 0, "clip unpack");
        expect_true(clip2.recording == 1 && clip2.frames == 12 && clip2.nbytes == 4096,
                    "clip fields");
        expect_true(strcmp(clip2.path, "usb") == 0, "clip path");

        memset(&frame, 0, sizeof(frame));
        frame.width = 1280;
        frame.height = 720;
        frame.nbytes = 900;
        n = nx2_usb_stream_frame_pack(&frame, frame_raw, sizeof(frame_raw));
        expect_true(n == 12, "stream pack");
        expect_true(nx2_usb_stream_frame_unpack(frame_raw, (size_t)n, &frame2) == 0,
                    "stream unpack");
        expect_true(frame2.width == 1280 && frame2.nbytes == 900, "stream fields");
        expect_true(NX2_USB_RECORD_START == 11 && NX2_USB_STREAM_FRAME == 19, "video types");
        expect_true(NX2_USB_LOG_PULL == 20 && NX2_USB_LOG_DATA == 21, "log types");
    }

    expect_true(strstr(nx2_usb_offline_message(), "not found") != NULL, "offline text");
    expect_true(NX2_USB_VID == 0x057Eu && NX2_USB_PID == 0x4E58u, "usb ids");

    if (g_fails) {
        fprintf(stderr, "%d usb proto tests failed\n", g_fails);
        return 1;
    }
    printf("usb proto tests passed\n");
    return 0;
}
