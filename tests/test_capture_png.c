#include "nx2/capture.h"

#include <stdio.h>
#include <stdlib.h>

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
    const uint32_t w = 32, h = 24;
    uint8_t *rgba = (uint8_t *)malloc(w * h * 4u);
    uint8_t *decoded = (uint8_t *)malloc(w * h * 4u);
    uint8_t *png = NULL;
    uint32_t png_len = 0;
    uint32_t rw = 0, rh = 0;
    const char *path = "/tmp/nx2-cap-encode.png";

    expect_true(rgba && decoded, "alloc");
    nx2_cap_fill_pattern(rgba, w, h, w * 4u);
    expect_true(nx2_cap_encode_png(w, h, rgba, w * 4u, &png, &png_len) == NX2_CAP_OK, "encode");
    expect_true(png && png_len > 8 && png[0] == 137 && png[1] == 80, "png magic");
    expect_true(nx2_cap_write_png(path, w, h, rgba, w * 4u) == NX2_CAP_OK, "write");
    expect_true(nx2_cap_read_png_rgba(path, &rw, &rh, decoded, w * h * 4u) == 0, "read");
    expect_true(rw == w && rh == h, "size");
    expect_true(nx2_cap_check_pattern(decoded, w, h, w * 4u) == 0, "pattern");

    free(png);
    free(rgba);
    free(decoded);
    if (g_fails) {
        fprintf(stderr, "%d capture png tests failed\n", g_fails);
        return 1;
    }
    printf("capture png tests passed\n");
    return 0;
}
