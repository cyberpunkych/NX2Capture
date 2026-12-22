/**
 * @file overlay.h
 * @brief In-process performance overlay layout for nx2-capture-sdk.
 *
 * Modes: Minimal, Compact, Full. Visibility, position, and opacity are
 * runtime settings. Layout writes into caller-owned or object-owned
 * buffers and does not allocate on the per-frame path.
 */
#ifndef NX2_OVERLAY_H
#define NX2_OVERLAY_H

#include "nx2/telemetry.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NX2_OVL_MAX_LINES 20
#define NX2_OVL_LINE_LEN 48
#define NX2_OVL_MAX_VERTS 8192
#define NX2_OVL_ATLAS_W 128
#define NX2_OVL_ATLAS_H 64
#define NX2_OVL_GLYPH 8
#define NX2_OVL_OPACITY_STEP 0.25f

typedef enum nx2_ovl_mode {
    NX2_OVL_MINIMAL = 0,
    NX2_OVL_COMPACT = 1,
    NX2_OVL_FULL = 2
} nx2_ovl_mode;

typedef enum nx2_ovl_anchor {
    NX2_OVL_TOP_LEFT = 0,
    NX2_OVL_TOP_RIGHT = 1,
    NX2_OVL_BOTTOM_LEFT = 2,
    NX2_OVL_BOTTOM_RIGHT = 3
} nx2_ovl_anchor;

typedef struct nx2_ovl_vertex {
    float x, y;
    float u, v;
    float r, g, b, a;
} nx2_ovl_vertex;

typedef struct nx2_overlay {
    int32_t visible;
    nx2_ovl_mode mode;
    nx2_ovl_anchor anchor;
    int32_t offset_x;
    int32_t offset_y;
    float opacity;
    float scale;
    uint8_t atlas[NX2_OVL_ATLAS_W * NX2_OVL_ATLAS_H];
    char lines[NX2_OVL_MAX_LINES][NX2_OVL_LINE_LEN];
    uint32_t line_count;
    nx2_ovl_vertex verts[NX2_OVL_MAX_VERTS];
    uint32_t vert_count;
} nx2_overlay;

void nx2_overlay_init(nx2_overlay *ovl);
void nx2_overlay_set_visible(nx2_overlay *ovl, int visible);
void nx2_overlay_toggle(nx2_overlay *ovl);
void nx2_overlay_set_mode(nx2_overlay *ovl, nx2_ovl_mode mode);
void nx2_overlay_cycle_mode(nx2_overlay *ovl);
void nx2_overlay_set_anchor(nx2_overlay *ovl, nx2_ovl_anchor anchor);
void nx2_overlay_nudge(nx2_overlay *ovl, int dx, int dy);
void nx2_overlay_set_opacity(nx2_overlay *ovl, float opacity);
void nx2_overlay_add_opacity(nx2_overlay *ovl, float delta);

const char *nx2_overlay_mode_name(nx2_ovl_mode mode);

/** Build text lines from a telemetry snapshot. Unavailable metrics print N/A. */
void nx2_overlay_format(nx2_overlay *ovl, const nx2_tel_stats *stats);

/**
 * Tessellate the current lines into pixel-space quads for a framebuffer
 * of `width` x `height`. No-op (vert_count 0) when hidden.
 */
void nx2_overlay_tessellate(nx2_overlay *ovl, uint32_t width, uint32_t height);

#ifdef __cplusplus
}
#endif

#endif /* NX2_OVERLAY_H */
