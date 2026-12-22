#include "nx2/video.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fails;

static void expect_true(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_fails++;
    }
}

static int file_has(const char *path, const char *tag)
{
    FILE *fp = fopen(path, "rb");
    uint8_t buf[8192];
    size_t n, i, tag_len;
    if (!fp)
        return 0;
    n = fread(buf, 1, sizeof(buf), fp);
    fclose(fp);
    if (n < 12 || memcmp(buf, "RIFF", 4) != 0)
        return 0;
    tag_len = strlen(tag);
    if (tag_len == 0 || tag_len > n)
        return 0;
    for (i = 0; i + tag_len <= n; i++) {
        if (memcmp(buf + i, tag, tag_len) == 0)
            return 1;
    }
    return 0;
}

int main(void)
{
    uint8_t rgba[16 * 8 * 4];
    uint8_t *jpeg = NULL;
    uint32_t jpeg_len = 0;
    uint32_t i;
    const char *path = "/tmp/nx2-video-test.avi";

    for (i = 0; i < 16u * 8u; i++) {
        rgba[i * 4 + 0] = (uint8_t)(i * 3u);
        rgba[i * 4 + 1] = 40;
        rgba[i * 4 + 2] = 200;
        rgba[i * 4 + 3] = 255;
    }

    expect_true(nx2_vid_encode_jpeg(rgba, 16, 8, 70, &jpeg, &jpeg_len) == 0, "jpeg encode");
    expect_true(jpeg != NULL && jpeg_len > 20, "jpeg bytes");
    expect_true(jpeg && jpeg[0] == 0xff && jpeg[1] == 0xd8, "jpeg soi");
    free(jpeg);

    expect_true(nx2_vid_avi_begin(path, 16, 8, 30) == 0, "avi begin");
    expect_true(nx2_vid_encode_jpeg(rgba, 16, 8, 70, &jpeg, &jpeg_len) == 0, "jpeg again");
    expect_true(nx2_vid_avi_append(jpeg, jpeg_len) == 0, "avi append");
    free(jpeg);
    expect_true(nx2_vid_avi_finish() == 0, "avi finish");
    expect_true(nx2_vid_avi_begin(path, 16, 8, 30) == 0, "avi begin timed");
    expect_true(nx2_vid_encode_jpeg(rgba, 16, 8, 70, &jpeg, &jpeg_len) == 0, "jpeg timed");
    expect_true(nx2_vid_avi_append(jpeg, jpeg_len) == 0, "avi append timed");
    free(jpeg);
    expect_true(nx2_vid_encode_jpeg(rgba, 16, 8, 70, &jpeg, &jpeg_len) == 0, "jpeg timed 2");
    expect_true(nx2_vid_avi_append(jpeg, jpeg_len) == 0, "avi append timed 2");
    free(jpeg);
    expect_true(nx2_vid_avi_set_timing(2, 100000000ull) == 0, "avi real timing");
    expect_true(nx2_vid_avi_finish() == 0, "avi finish timed");
    {
        FILE *fp = fopen(path, "rb");
        uint8_t buf[36];
        uint32_t usec = 0;
        expect_true(fp != NULL && fread(buf, 1, sizeof(buf), fp) == sizeof(buf),
                    "timed avi header");
        if (fp)
            fclose(fp);
        usec = (uint32_t)buf[32] | ((uint32_t)buf[33] << 8) | ((uint32_t)buf[34] << 16) |
               ((uint32_t)buf[35] << 24);
        expect_true(usec == 50000u, "timed avi usec per frame");
    }
    expect_true(nx2_vid_cfr_frames(1000000000ull, 30) == 30, "cfr 30 fps one second");
    expect_true(nx2_vid_cfr_frames(1000000000ull, 60) == 60, "cfr 60 fps one second");
    expect_true(nx2_vid_cfr_frames(49533333333ull, 30) == 1486, "cfr 30 fps matches 49.533s");
    expect_true(nx2_vid_cfr_frames(0, 30) == 1, "cfr keeps one frame");
    expect_true(nx2_vid_avi_begin(path, 16, 8, 30) == 0, "avi begin cfr");
    for (i = 0; i < 30; i++) {
        expect_true(nx2_vid_encode_jpeg(rgba, 16, 8, 70, &jpeg, &jpeg_len) == 0, "jpeg cfr");
        expect_true(nx2_vid_avi_append(jpeg, jpeg_len) == 0, "avi append cfr");
        free(jpeg);
        jpeg = NULL;
    }
    expect_true(nx2_vid_avi_finish() == 0, "avi finish cfr");
    {
        FILE *fp = fopen(path, "rb");
        uint8_t buf[52];
        uint32_t usec = 0;
        uint32_t frames = 0;
        expect_true(fp != NULL && fread(buf, 1, sizeof(buf), fp) == sizeof(buf),
                    "cfr avi header");
        if (fp)
            fclose(fp);
        usec = (uint32_t)buf[32] | ((uint32_t)buf[33] << 8) | ((uint32_t)buf[34] << 16) |
               ((uint32_t)buf[35] << 24);
        frames = (uint32_t)buf[48] | ((uint32_t)buf[49] << 8) | ((uint32_t)buf[50] << 16) |
                 ((uint32_t)buf[51] << 24);
        expect_true(usec == 33333u, "cfr avi usec 30 fps");
        expect_true(frames == 30, "cfr avi 30 frames");
    }
    expect_true(file_has(path, "AVI "), "avi riff");
    expect_true(file_has(path, "MJPG"), "avi mjpg");
    expect_true(file_has(path, "00dc"), "avi frame chunk");

    expect_true(nx2_vid_init(16, 8) == 0, "video init");
    expect_true(nx2_vid_submit_rgba(rgba, 16, 8) == -1, "inactive submit");
    expect_true(nx2_vid_record_start() == 0, "usb record start");
    expect_true(nx2_vid_submit_rgba(rgba, 16, 8) == 0, "record submit");
    {
        const uint8_t *qj = NULL;
        uint32_t qlen = 0, qw = 0, qh = 0;
        nx2_vid_status st;
        expect_true(nx2_vid_take_stream_jpeg(&qj, &qlen, &qw, &qh) == 1, "usb jpeg ready");
        expect_true(qj != NULL && qlen > 20 && qw == 16 && qh == 8, "usb jpeg fields");
        nx2_vid_release_stream_jpeg();
        nx2_vid_get_status(&st);
        expect_true(st.recording == 1 && strcmp(st.path, "usb") == 0, "usb record path");
        expect_true(nx2_vid_record_stop(&st) == 0, "usb record stop");
    }
    nx2_vid_shutdown();

    if (g_fails) {
        fprintf(stderr, "%d video tests failed\n", g_fails);
        return 1;
    }
    printf("video tests passed\n");
    return 0;
}
