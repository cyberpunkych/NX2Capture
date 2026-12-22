#include "nx2/overlay.h"

#include <stdio.h>
#include <string.h>

/* 8x8 glyphs: space, 0-9, A-Z, then - : . % / + */
static const uint8_t FONT8[][8] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, /* space */
    {0x3C, 0x66, 0x6E, 0x76, 0x66, 0x66, 0x3C, 0x00}, /* 0 */
    {0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00},
    {0x3C, 0x66, 0x06, 0x0C, 0x18, 0x30, 0x7E, 0x00},
    {0x3C, 0x66, 0x06, 0x1C, 0x06, 0x66, 0x3C, 0x00},
    {0x0C, 0x1C, 0x3C, 0x6C, 0x7E, 0x0C, 0x0C, 0x00},
    {0x7E, 0x60, 0x7C, 0x06, 0x06, 0x66, 0x3C, 0x00},
    {0x1C, 0x30, 0x60, 0x7C, 0x66, 0x66, 0x3C, 0x00},
    {0x7E, 0x06, 0x0C, 0x18, 0x30, 0x30, 0x30, 0x00},
    {0x3C, 0x66, 0x66, 0x3C, 0x66, 0x66, 0x3C, 0x00},
    {0x3C, 0x66, 0x66, 0x3E, 0x06, 0x0C, 0x38, 0x00}, /* 9 */
    {0x18, 0x3C, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x00}, /* A */
    {0x7C, 0x66, 0x66, 0x7C, 0x66, 0x66, 0x7C, 0x00},
    {0x3C, 0x66, 0x60, 0x60, 0x60, 0x66, 0x3C, 0x00},
    {0x78, 0x6C, 0x66, 0x66, 0x66, 0x6C, 0x78, 0x00},
    {0x7E, 0x60, 0x60, 0x7C, 0x60, 0x60, 0x7E, 0x00},
    {0x7E, 0x60, 0x60, 0x7C, 0x60, 0x60, 0x60, 0x00},
    {0x3C, 0x66, 0x60, 0x6E, 0x66, 0x66, 0x3C, 0x00},
    {0x66, 0x66, 0x66, 0x7E, 0x66, 0x66, 0x66, 0x00},
    {0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00},
    {0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x6C, 0x38, 0x00},
    {0x66, 0x6C, 0x78, 0x70, 0x78, 0x6C, 0x66, 0x00},
    {0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x7E, 0x00},
    {0x63, 0x77, 0x7F, 0x6B, 0x63, 0x63, 0x63, 0x00},
    {0x66, 0x76, 0x7E, 0x7E, 0x6E, 0x66, 0x66, 0x00},
    {0x3C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00},
    {0x7C, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60, 0x00},
    {0x3C, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x0E, 0x00},
    {0x7C, 0x66, 0x66, 0x7C, 0x78, 0x6C, 0x66, 0x00},
    {0x3C, 0x66, 0x60, 0x3C, 0x06, 0x66, 0x3C, 0x00},
    {0x7E, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00},
    {0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x00},
    {0x66, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x18, 0x00},
    {0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0x00},
    {0x66, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0x66, 0x00},
    {0x66, 0x66, 0x66, 0x3C, 0x18, 0x18, 0x18, 0x00},
    {0x7E, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x7E, 0x00}, /* Z */
    {0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00}, /* - */
    {0x00, 0x18, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00}, /* : */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x00}, /* . */
    {0x62, 0x64, 0x08, 0x10, 0x26, 0x46, 0x00, 0x00}, /* % */
    {0x06, 0x0C, 0x18, 0x30, 0x60, 0xC0, 0x00, 0x00}, /* / */
    {0x00, 0x18, 0x18, 0x7E, 0x18, 0x18, 0x00, 0x00}, /* + */
};

static int glyph_index(char c)
{
    if (c >= 'a' && c <= 'z')
        c = (char)(c - 'a' + 'A');
    if (c == ' ')
        return 0;
    if (c >= '0' && c <= '9')
        return 1 + (c - '0');
    if (c >= 'A' && c <= 'Z')
        return 11 + (c - 'A');
    if (c == '-')
        return 37;
    if (c == ':')
        return 38;
    if (c == '.')
        return 39;
    if (c == '%')
        return 40;
    if (c == '/')
        return 41;
    if (c == '+')
        return 42;
    return 0;
}

static void atlas_build(nx2_overlay *ovl)
{
    int g;
    memset(ovl->atlas, 0, sizeof(ovl->atlas));
    /* Solid white texel at (0,0) for background quads. */
    ovl->atlas[0] = 255;
    for (g = 0; g < 43; g++) {
        int col = g % 16;
        int row = g / 16;
        int y, x;
        for (y = 0; y < 8; y++) {
            uint8_t bits = FONT8[g][y];
            for (x = 0; x < 8; x++) {
                int px = col * 8 + x;
                int py = 8 + row * 8 + y;
                if (bits & (0x80 >> x))
                    ovl->atlas[py * NX2_OVL_ATLAS_W + px] = 255;
            }
        }
    }
}

void nx2_overlay_init(nx2_overlay *ovl)
{
    if (!ovl)
        return;
    memset(ovl, 0, sizeof(*ovl));
    ovl->visible = 1;
    ovl->mode = NX2_OVL_COMPACT;
    ovl->anchor = NX2_OVL_TOP_LEFT;
    ovl->offset_x = 16;
    ovl->offset_y = 16;
    ovl->opacity = 1.0f;
    ovl->scale = 2.0f;
    atlas_build(ovl);
}

void nx2_overlay_set_visible(nx2_overlay *ovl, int visible)
{
    if (ovl)
        ovl->visible = visible ? 1 : 0;
}

void nx2_overlay_toggle(nx2_overlay *ovl)
{
    if (ovl)
        ovl->visible = !ovl->visible;
}

void nx2_overlay_set_mode(nx2_overlay *ovl, nx2_ovl_mode mode)
{
    if (!ovl)
        return;
    if (mode < NX2_OVL_MINIMAL || mode > NX2_OVL_FULL)
        mode = NX2_OVL_COMPACT;
    ovl->mode = mode;
}

void nx2_overlay_cycle_mode(nx2_overlay *ovl)
{
    if (!ovl)
        return;
    ovl->mode = (nx2_ovl_mode)((ovl->mode + 1) % 3);
}

void nx2_overlay_set_anchor(nx2_overlay *ovl, nx2_ovl_anchor anchor)
{
    if (ovl)
        ovl->anchor = anchor;
}

void nx2_overlay_nudge(nx2_overlay *ovl, int dx, int dy)
{
    if (!ovl)
        return;
    ovl->offset_x += dx;
    ovl->offset_y += dy;
}

void nx2_overlay_set_opacity(nx2_overlay *ovl, float opacity)
{
    if (!ovl)
        return;
    if (opacity < 0.15f)
        opacity = 0.15f;
    if (opacity > 1.0f)
        opacity = 1.0f;
    ovl->opacity = opacity;
}

void nx2_overlay_add_opacity(nx2_overlay *ovl, float delta)
{
    if (ovl)
        nx2_overlay_set_opacity(ovl, ovl->opacity + delta);
}

const char *nx2_overlay_mode_name(nx2_ovl_mode mode)
{
    switch (mode) {
    case NX2_OVL_MINIMAL:
        return "MINIMAL";
    case NX2_OVL_FULL:
        return "FULL";
    case NX2_OVL_COMPACT:
    default:
        return "COMPACT";
    }
}

static void add_line(nx2_overlay *ovl, const char *text)
{
    if (ovl->line_count >= NX2_OVL_MAX_LINES)
        return;
    snprintf(ovl->lines[ovl->line_count], NX2_OVL_LINE_LEN, "%s", text);
    ovl->line_count++;
}

static void fmt_opt_f64(char *dst, size_t n, const char *label, nx2_tel_opt_f64 m,
                        const char *unit)
{
    if (m.state == NX2_TEL_AVAILABLE)
        snprintf(dst, n, "%s %.2f%s", label, m.value, unit);
    else
        snprintf(dst, n, "%s N/A", label);
}

static void fmt_mem(char *dst, size_t n, nx2_tel_opt_u64 m)
{
    if (m.state == NX2_TEL_AVAILABLE)
        snprintf(dst, n, "MEM %.1f MB", (double)m.value / (1024.0 * 1024.0));
    else
        snprintf(dst, n, "MEM N/A");
}

void nx2_overlay_format(nx2_overlay *ovl, const nx2_tel_stats *stats)
{
    char buf[NX2_OVL_LINE_LEN];

    if (!ovl)
        return;
    ovl->line_count = 0;
    if (!stats) {
        add_line(ovl, "NO STATS");
        return;
    }

    snprintf(buf, sizeof(buf), "FPS %.1f", stats->instant_fps);
    add_line(ovl, buf);
    snprintf(buf, sizeof(buf), "OPA %d%%", (int)(ovl->opacity * 100.0f + 0.5f));
    add_line(ovl, buf);
    if (ovl->mode == NX2_OVL_MINIMAL)
        return;

    snprintf(buf, sizeof(buf), "AVG %.1f  FT %.2f", stats->average_fps, stats->frame_time_ms);
    add_line(ovl, buf);
    snprintf(buf, sizeof(buf), "CPU %.2f MS", stats->cpu_prepare_ms);
    add_line(ovl, buf);
    fmt_opt_f64(buf, sizeof(buf), "GPU", stats->gpu_time_ms, " MS");
    add_line(ovl, buf);
    if (ovl->mode == NX2_OVL_COMPACT)
        return;

    snprintf(buf, sizeof(buf), "1%% %.1f  0.1%% %.1f", stats->low_1pct_fps, stats->low_01pct_fps);
    add_line(ovl, buf);
    snprintf(buf, sizeof(buf), "MIN %.2f  MAX %.2f", stats->min_frame_time_ms,
             stats->max_frame_time_ms);
    add_line(ovl, buf);
    snprintf(buf, sizeof(buf), "P50 %.2f P95 %.2f", stats->p50_frame_time_ms,
             stats->p95_frame_time_ms);
    add_line(ovl, buf);
    snprintf(buf, sizeof(buf), "P99 %.2f", stats->p99_frame_time_ms);
    add_line(ovl, buf);
    snprintf(buf, sizeof(buf), "SLOW %llu DROP %llu", (unsigned long long)stats->slow_frames,
             (unsigned long long)stats->dropped_frames);
    add_line(ovl, buf);
    fmt_mem(buf, sizeof(buf), stats->process_memory_bytes);
    add_line(ovl, buf);
    fmt_opt_f64(buf, sizeof(buf), "CPUCLK", stats->cpu_clock_hz, "");
    add_line(ovl, buf);
    fmt_opt_f64(buf, sizeof(buf), "GPUCLK", stats->gpu_clock_hz, "");
    add_line(ovl, buf);
    fmt_opt_f64(buf, sizeof(buf), "SOC", stats->soc_temp_c, "C");
    add_line(ovl, buf);
    fmt_opt_f64(buf, sizeof(buf), "FAN", stats->fan_level, "");
    add_line(ovl, buf);
    fmt_opt_f64(buf, sizeof(buf), "GPULOAD", stats->gpu_load_pct, "");
    add_line(ovl, buf);
}

static void push_vert(nx2_overlay *ovl, float x, float y, float u, float v, float r, float g,
                      float b, float a)
{
    nx2_ovl_vertex *vt;
    if (ovl->vert_count >= NX2_OVL_MAX_VERTS)
        return;
    vt = &ovl->verts[ovl->vert_count++];
    vt->x = x;
    vt->y = y;
    vt->u = u;
    vt->v = v;
    vt->r = r;
    vt->g = g;
    vt->b = b;
    vt->a = a;
}

static void push_quad(nx2_overlay *ovl, float x0, float y0, float x1, float y1, float u0, float v0,
                      float u1, float v1, float r, float g, float b, float a)
{
    push_vert(ovl, x0, y0, u0, v0, r, g, b, a);
    push_vert(ovl, x1, y0, u1, v0, r, g, b, a);
    push_vert(ovl, x1, y1, u1, v1, r, g, b, a);
    push_vert(ovl, x0, y0, u0, v0, r, g, b, a);
    push_vert(ovl, x1, y1, u1, v1, r, g, b, a);
    push_vert(ovl, x0, y1, u0, v1, r, g, b, a);
}

void nx2_overlay_tessellate(nx2_overlay *ovl, uint32_t width, uint32_t height)
{
    float glyph, pad, box_w, box_h, x, y, a;
    uint32_t i, c, max_chars = 0;
    const float white_u = 0.5f / (float)NX2_OVL_ATLAS_W;
    const float white_v = 0.5f / (float)NX2_OVL_ATLAS_H;

    if (!ovl)
        return;
    ovl->vert_count = 0;
    if (!ovl->visible || ovl->line_count == 0 || width == 0 || height == 0)
        return;

    glyph = (float)NX2_OVL_GLYPH * ovl->scale;
    pad = 6.0f * ovl->scale * 0.5f;
    for (i = 0; i < ovl->line_count; i++) {
        uint32_t n = (uint32_t)strlen(ovl->lines[i]);
        if (n > max_chars)
            max_chars = n;
    }
    box_w = pad * 2.0f + (float)max_chars * glyph;
    box_h = pad * 2.0f + (float)ovl->line_count * glyph;
    x = (float)ovl->offset_x;
    y = (float)ovl->offset_y;
    if (ovl->anchor == NX2_OVL_TOP_RIGHT || ovl->anchor == NX2_OVL_BOTTOM_RIGHT)
        x = (float)width - box_w - (float)ovl->offset_x;
    if (ovl->anchor == NX2_OVL_BOTTOM_LEFT || ovl->anchor == NX2_OVL_BOTTOM_RIGHT)
        y = (float)height - box_h - (float)ovl->offset_y;

    a = ovl->opacity;
    /* Panel is a distinct blue so alpha changes are visible against the probe clear. */
    push_quad(ovl, x, y, x + box_w, y + box_h, white_u, white_v, white_u, white_v, 0.10f, 0.42f,
              0.78f, a);

    for (i = 0; i < ovl->line_count; i++) {
        float tx = x + pad;
        float ty = y + pad + (float)i * glyph;
        for (c = 0; ovl->lines[i][c] != '\0'; c++) {
            int gi = glyph_index(ovl->lines[i][c]);
            int col = gi % 16;
            int row = gi / 16;
            float u0 = (float)(col * 8) / (float)NX2_OVL_ATLAS_W;
            float v0 = (float)(8 + row * 8) / (float)NX2_OVL_ATLAS_H;
            float u1 = (float)(col * 8 + 8) / (float)NX2_OVL_ATLAS_W;
            float v1 = (float)(8 + row * 8 + 8) / (float)NX2_OVL_ATLAS_H;
            push_quad(ovl, tx, ty, tx + glyph, ty + glyph, u0, v0, u1, v1, 0.92f, 0.95f, 1.0f, a);
            tx += glyph;
        }
    }
}
