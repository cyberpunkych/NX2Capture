#include "nx2/overlay.h"
#include "nx2/telemetry.h"

#include <stdio.h>
#include <string.h>

static int g_fails;

static void expect_true(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_fails++;
    }
}

static void fill_stats(nx2_tel_stats *stats)
{
    memset(stats, 0, sizeof(*stats));
    stats->instant_fps = 59.5;
    stats->average_fps = 58.0;
    stats->frame_time_ms = 16.8;
    stats->cpu_prepare_ms = 1.25;
    stats->gpu_time_ms.state = NX2_TEL_UNAVAILABLE;
    stats->low_1pct_fps = 40.0;
    stats->low_01pct_fps = 30.0;
    stats->min_frame_time_ms = 15.0;
    stats->max_frame_time_ms = 22.0;
    stats->p50_frame_time_ms = 16.6;
    stats->p95_frame_time_ms = 18.0;
    stats->p99_frame_time_ms = 20.0;
    stats->slow_frames = 2;
    stats->dropped_frames = 1;
    stats->process_memory_bytes.state = NX2_TEL_AVAILABLE;
    stats->process_memory_bytes.value = 32ull * 1024ull * 1024ull;
    stats->cpu_clock_hz.state = NX2_TEL_UNAVAILABLE;
    stats->gpu_clock_hz.state = NX2_TEL_UNAVAILABLE;
    stats->soc_temp_c.state = NX2_TEL_UNAVAILABLE;
    stats->fan_level.state = NX2_TEL_UNAVAILABLE;
    stats->gpu_load_pct.state = NX2_TEL_UNAVAILABLE;
}

int main(void)
{
    nx2_overlay ovl;
    nx2_tel_stats stats;
    uint32_t i;
    int saw_na = 0;

    fill_stats(&stats);
    nx2_overlay_init(&ovl);

    expect_true(ovl.visible == 1, "overlay starts visible");
    expect_true(ovl.mode == NX2_OVL_COMPACT, "overlay starts compact");
    expect_true(ovl.atlas[0] == 255, "white atlas texel");

    nx2_overlay_format(&ovl, &stats);
    expect_true(ovl.line_count == 5, "compact line count");
    expect_true(strstr(ovl.lines[0], "FPS") != NULL, "compact fps line");
    expect_true(strstr(ovl.lines[1], "OPA") != NULL, "compact opacity line");
    expect_true(strstr(ovl.lines[4], "N/A") != NULL, "gpu unavailable");

    nx2_overlay_tessellate(&ovl, 1280, 720);
    expect_true(ovl.vert_count > 0, "visible tessellation");

    nx2_overlay_set_mode(&ovl, NX2_OVL_MINIMAL);
    nx2_overlay_format(&ovl, &stats);
    expect_true(ovl.line_count == 2, "minimal line count");
    expect_true(strstr(ovl.lines[1], "OPA") != NULL, "minimal opacity line");

    nx2_overlay_set_mode(&ovl, NX2_OVL_FULL);
    nx2_overlay_format(&ovl, &stats);
    expect_true(ovl.line_count > 4, "full line count");
    for (i = 0; i < ovl.line_count; i++) {
        if (strstr(ovl.lines[i], "N/A"))
            saw_na = 1;
    }
    expect_true(saw_na, "full mode shows unavailable system metrics");

    nx2_overlay_toggle(&ovl);
    nx2_overlay_tessellate(&ovl, 1280, 720);
    expect_true(ovl.vert_count == 0, "hidden tessellation is empty");

    nx2_overlay_set_visible(&ovl, 1);
    nx2_overlay_cycle_mode(&ovl);
    expect_true(ovl.mode == NX2_OVL_MINIMAL, "cycle full -> minimal");

    nx2_overlay_set_opacity(&ovl, 1.0f);
    nx2_overlay_add_opacity(&ovl, -NX2_OVL_OPACITY_STEP);
    expect_true(ovl.opacity > 0.74f && ovl.opacity < 0.76f, "L step lowers opacity");
    nx2_overlay_format(&ovl, &stats);
    nx2_overlay_tessellate(&ovl, 1280, 720);
    expect_true(ovl.vert_count > 0 && ovl.verts[0].a > 0.74f && ovl.verts[0].a < 0.76f,
                "panel alpha follows opacity");
    expect_true(ovl.verts[0].b > 0.70f, "panel color contrasts with clear");

    nx2_overlay_set_opacity(&ovl, 0.01f);
    expect_true(ovl.opacity == 0.15f, "opacity floor");
    nx2_overlay_add_opacity(&ovl, 2.0f);
    expect_true(ovl.opacity == 1.0f, "opacity ceiling");

    nx2_overlay_nudge(&ovl, 8, -4);
    expect_true(ovl.offset_x == 24 && ovl.offset_y == 12, "nudge position");

    if (g_fails) {
        fprintf(stderr, "%d overlay test(s) failed\n", g_fails);
        return 1;
    }
    printf("overlay layout tests passed\n");
    return 0;
}
