#include "nx2/capture.h"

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

int main(void)
{
    const uint32_t w = 32, h = 24, pitch = 32 * 4 + 16;
    uint8_t *pitched;
    uint8_t *rgba;
    uint8_t *bgra;
    uint8_t *decoded;
    nx2_cap_frame frame;
    nx2_cap_config cfg;
    nx2_cap_request req;
    uint32_t x, y, rw = 0, rh = 0;
    char png_path[] = "/tmp/nx2-cap-pattern.png";
    char raw_path[] = "/tmp/nx2-cap-pattern.rgba";

    pitched = (uint8_t *)calloc(1, pitch * h);
    rgba = (uint8_t *)malloc(w * h * 4u);
    bgra = (uint8_t *)malloc(pitch * h);
    decoded = (uint8_t *)malloc(w * h * 4u);
    expect_true(pitched && rgba && bgra && decoded, "alloc");

    nx2_cap_fill_pattern(pitched, w, h, pitch);
    expect_true(nx2_cap_check_pattern(pitched, w, h, pitch) == 0, "pitched pattern");

    memset(&frame, 0, sizeof(frame));
    frame.width = w;
    frame.height = h;
    frame.pitch = pitch;
    frame.format = NX2_CAP_FMT_RGBA8;
    frame.pixels = pitched;
    frame.pixels_bytes = pitch * h;
    expect_true(nx2_cap_convert_rgba(&frame, rgba, w * h * 4u) == 0, "rgba convert");
    expect_true(nx2_cap_check_pattern(rgba, w, h, w * 4u) == 0, "tight pattern");

    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            const uint8_t *s = pitched + y * pitch + x * 4;
            uint8_t *d = bgra + y * pitch + x * 4;
            d[0] = s[2];
            d[1] = s[1];
            d[2] = s[0];
            d[3] = s[3];
        }
    }
    frame.format = NX2_CAP_FMT_BGRA8;
    frame.pixels = bgra;
    expect_true(nx2_cap_convert_rgba(&frame, rgba, w * h * 4u) == 0, "bgra convert");
    expect_true(nx2_cap_check_pattern(rgba, w, h, w * 4u) == 0, "bgra to pattern");

    expect_true(nx2_cap_write_png(png_path, w, h, rgba, w * 4u) == NX2_CAP_OK, "png write");
    expect_true(nx2_cap_read_png_rgba(png_path, &rw, &rh, decoded, w * h * 4u) == 0, "png read");
    expect_true(rw == w && rh == h, "png size");
    expect_true(nx2_cap_check_pattern(decoded, w, h, w * 4u) == 0, "png pattern");

    expect_true(nx2_cap_write_raw_rgba(raw_path, w, h, rgba, w * 4u) == NX2_CAP_OK, "raw write");

    nx2_cap_config_defaults(&cfg);
    expect_true(cfg.save_png == 1 && cfg.save_raw == 0, "config defaults");
    nx2_cap_request_init(&req);
    expect_true(nx2_cap_request_api(&req) == NX2_CAP_OK, "api request");
    expect_true(nx2_cap_request_manual(&req) == NX2_CAP_BUSY, "busy request");
    expect_true(nx2_cap_request_on_error(&req, &cfg) == NX2_CAP_UNAVAILABLE, "auto off");
    cfg.auto_on_error = 1;
    req.pending = 0;
    expect_true(nx2_cap_request_on_error(&req, &cfg) == NX2_CAP_OK, "auto on");

    rgba[0] ^= 0xff;
    expect_true(nx2_cap_check_pattern(rgba, w, h, w * 4u) != 0, "pattern mismatch");

    free(pitched);
    free(rgba);
    free(bgra);
    free(decoded);

    if (g_fails) {
        fprintf(stderr, "%d capture pattern test(s) failed\n", g_fails);
        return 1;
    }
    printf("capture pattern tests passed\n");
    return 0;
}
