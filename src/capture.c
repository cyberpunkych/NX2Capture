#include "nx2/capture.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>

static uint32_t crc_table[256];
static int crc_ready;

static void crc_init(void)
{
    uint32_t n, k, c;
    if (crc_ready)
        return;
    for (n = 0; n < 256; n++) {
        c = n;
        for (k = 0; k < 8; k++)
            c = (c & 1u) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
        crc_table[n] = c;
    }
    crc_ready = 1;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len)
{
    size_t i;
    crc_init();
    crc ^= 0xffffffffu;
    for (i = 0; i < len; i++)
        crc = crc_table[(crc ^ buf[i]) & 0xffu] ^ (crc >> 8);
    return crc ^ 0xffffffffu;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

void nx2_cap_config_defaults(nx2_cap_config *cfg)
{
    if (!cfg)
        return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->save_png = 1;
    cfg->save_raw = 0;
    cfg->auto_on_error = 0;
    snprintf(cfg->dir, sizeof(cfg->dir), "%s", NX2_CAP_SCREENSHOT_DIR);
}

int nx2_cap_ensure_dirs(const char *dir)
{
    if (mkdir("sdmc:/switch", 0777) != 0 && errno != EEXIST)
        return -1;
    if (mkdir("sdmc:/switch/nx2-capture", 0777) != 0 && errno != EEXIST)
        return -1;
    if (!dir || !dir[0])
        dir = NX2_CAP_SCREENSHOT_DIR;
    if (mkdir(dir, 0777) != 0 && errno != EEXIST)
        return -1;
    return 0;
}

void nx2_cap_request_init(nx2_cap_request *req)
{
    if (req)
        memset(req, 0, sizeof(*req));
}

static nx2_cap_status request_set(nx2_cap_request *req)
{
    if (!req)
        return NX2_CAP_BAD_ARG;
    if (req->pending)
        return NX2_CAP_BUSY;
    req->pending = 1;
    req->serial++;
    return NX2_CAP_OK;
}

nx2_cap_status nx2_cap_request_manual(nx2_cap_request *req)
{
    return request_set(req);
}

nx2_cap_status nx2_cap_request_api(nx2_cap_request *req)
{
    return request_set(req);
}

nx2_cap_status nx2_cap_request_on_error(nx2_cap_request *req, const nx2_cap_config *cfg)
{
    if (!cfg || !cfg->auto_on_error)
        return NX2_CAP_UNAVAILABLE;
    return request_set(req);
}

uint32_t nx2_cap_frame_pitch(const nx2_cap_frame *frame)
{
    if (!frame)
        return 0;
    if (frame->pitch)
        return frame->pitch;
    return frame->width * 4u;
}

int nx2_cap_convert_rgba(const nx2_cap_frame *frame, uint8_t *dst, uint32_t dst_bytes)
{
    uint32_t y, x, pitch, need;
    if (!frame || !frame->pixels || !dst || frame->width == 0 || frame->height == 0)
        return -1;
    need = frame->width * frame->height * 4u;
    if (dst_bytes < need)
        return -1;
    pitch = nx2_cap_frame_pitch(frame);
    if (frame->pixels_bytes < pitch * frame->height)
        return -1;
    if (frame->format != NX2_CAP_FMT_RGBA8 && frame->format != NX2_CAP_FMT_BGRA8)
        return -1;

    for (y = 0; y < frame->height; y++) {
        const uint8_t *src = frame->pixels + (size_t)y * pitch;
        uint8_t *row = dst + (size_t)y * frame->width * 4u;
        for (x = 0; x < frame->width; x++) {
            if (frame->format == NX2_CAP_FMT_BGRA8) {
                row[x * 4 + 0] = src[x * 4 + 2];
                row[x * 4 + 1] = src[x * 4 + 1];
                row[x * 4 + 2] = src[x * 4 + 0];
                row[x * 4 + 3] = src[x * 4 + 3];
            } else {
                memcpy(row + x * 4, src + x * 4, 4);
            }
        }
    }
    return 0;
}

static int append_chunk(uint8_t *dst, uint32_t *off, uint32_t cap, const char *type,
                        const uint8_t *data, uint32_t len)
{
    uint32_t crc;
    if (*off + 12u + len > cap)
        return -1;
    put_be32(dst + *off, len);
    memcpy(dst + *off + 4, type, 4);
    if (len && data)
        memcpy(dst + *off + 8, data, len);
    crc = crc32_update(0, dst + *off + 4, 4);
    if (len && data)
        crc = crc32_update(crc, data, len);
    put_be32(dst + *off + 8 + len, crc);
    *off += 12u + len;
    return 0;
}

nx2_cap_status nx2_cap_encode_png(uint32_t width, uint32_t height, const uint8_t *rgba,
                                  uint32_t pitch, uint8_t **out, uint32_t *out_len)
{
    uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    uint8_t ihdr[13];
    uint8_t *raw = NULL;
    uint8_t *comp = NULL;
    uint8_t *png = NULL;
    uint32_t y, raw_len, comp_len, cap, off;
    uLong bound;
    int rc;

    if (!rgba || !out || !out_len || width == 0 || height == 0)
        return NX2_CAP_BAD_ARG;
    *out = NULL;
    *out_len = 0;
    if (pitch == 0)
        pitch = width * 4u;

    raw_len = height * (1u + width * 4u);
    raw = (uint8_t *)malloc(raw_len);
    if (!raw)
        return NX2_CAP_IO;
    for (y = 0; y < height; y++) {
        raw[y * (1u + width * 4u)] = 0;
        memcpy(raw + y * (1u + width * 4u) + 1u, rgba + (size_t)y * pitch, width * 4u);
    }
    bound = compressBound(raw_len);
    comp = (uint8_t *)malloc((size_t)bound);
    if (!comp) {
        free(raw);
        return NX2_CAP_IO;
    }
    rc = compress2(comp, &bound, raw, raw_len, Z_BEST_SPEED);
    free(raw);
    if (rc != Z_OK) {
        free(comp);
        return NX2_CAP_IO;
    }
    comp_len = (uint32_t)bound;

    cap = 8u + 25u + 12u + comp_len + 12u;
    png = (uint8_t *)malloc(cap);
    if (!png) {
        free(comp);
        return NX2_CAP_IO;
    }
    memcpy(png, sig, 8);
    put_be32(ihdr, width);
    put_be32(ihdr + 4, height);
    ihdr[8] = 8;
    ihdr[9] = 6;
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    off = 8;
    if (append_chunk(png, &off, cap, "IHDR", ihdr, 13) != 0 ||
        append_chunk(png, &off, cap, "IDAT", comp, comp_len) != 0 ||
        append_chunk(png, &off, cap, "IEND", NULL, 0) != 0) {
        free(comp);
        free(png);
        return NX2_CAP_IO;
    }
    free(comp);
    *out = png;
    *out_len = off;
    return NX2_CAP_OK;
}

nx2_cap_status nx2_cap_write_png(const char *path, uint32_t width, uint32_t height,
                                 const uint8_t *rgba, uint32_t pitch)
{
    FILE *fp;
    uint8_t *png = NULL;
    uint32_t png_len = 0;
    nx2_cap_status st;

    if (!path)
        return NX2_CAP_BAD_ARG;
    st = nx2_cap_encode_png(width, height, rgba, pitch, &png, &png_len);
    if (st != NX2_CAP_OK)
        return st;
    fp = fopen(path, "wb");
    if (!fp) {
        free(png);
        return NX2_CAP_IO;
    }
    if (fwrite(png, 1, png_len, fp) != png_len) {
        fclose(fp);
        free(png);
        return NX2_CAP_IO;
    }
    fclose(fp);
    free(png);
    return NX2_CAP_OK;
}

nx2_cap_status nx2_cap_write_raw_rgba(const char *path, uint32_t width, uint32_t height,
                                      const uint8_t *rgba, uint32_t pitch)
{
    FILE *fp;
    uint8_t hdr[16];
    uint32_t y;

    if (!path || !rgba || width == 0 || height == 0)
        return NX2_CAP_BAD_ARG;
    if (pitch == 0)
        pitch = width * 4u;
    fp = fopen(path, "wb");
    if (!fp)
        return NX2_CAP_IO;
    memcpy(hdr, "NX2R", 4);
    put_be32(hdr + 4, width);
    put_be32(hdr + 8, height);
    put_be32(hdr + 12, 1); /* RGBA8 */
    if (fwrite(hdr, 1, 16, fp) != 16) {
        fclose(fp);
        return NX2_CAP_IO;
    }
    for (y = 0; y < height; y++) {
        if (fwrite(rgba + (size_t)y * pitch, 1, width * 4u, fp) != width * 4u) {
            fclose(fp);
            return NX2_CAP_IO;
        }
    }
    fclose(fp);
    return NX2_CAP_OK;
}

nx2_cap_status nx2_cap_save(const nx2_cap_config *cfg, const nx2_cap_frame *frame,
                            const char *stem, char *png_path, char *raw_path)
{
    uint8_t *rgba;
    uint32_t bytes, pitch;
    nx2_cap_status st = NX2_CAP_OK;
    char path[512];

    if (!cfg || !frame || !stem)
        return NX2_CAP_BAD_ARG;
    if (strlen(cfg->dir) + strlen(stem) + 8 >= sizeof(path))
        return NX2_CAP_BAD_ARG;
    if (nx2_cap_ensure_dirs(cfg->dir) != 0)
        return NX2_CAP_IO;

    bytes = frame->width * frame->height * 4u;
    rgba = (uint8_t *)malloc(bytes);
    if (!rgba)
        return NX2_CAP_IO;
    if (nx2_cap_convert_rgba(frame, rgba, bytes) != 0) {
        free(rgba);
        return NX2_CAP_UNSUPPORTED_FORMAT;
    }
    pitch = frame->width * 4u;

    if (png_path)
        png_path[0] = '\0';
    if (raw_path)
        raw_path[0] = '\0';

    if (cfg->save_png) {
        snprintf(path, sizeof(path), "%s/%s.png", cfg->dir, stem);
        st = nx2_cap_write_png(path, frame->width, frame->height, rgba, pitch);
        if (st == NX2_CAP_OK && png_path) {
            size_t n = strlen(path);
            if (n >= NX2_CAP_PATH_MAX)
                n = NX2_CAP_PATH_MAX - 1;
            memcpy(png_path, path, n);
            png_path[n] = '\0';
        }
    }
    if (st == NX2_CAP_OK && cfg->save_raw) {
        snprintf(path, sizeof(path), "%s/%s.rgba", cfg->dir, stem);
        st = nx2_cap_write_raw_rgba(path, frame->width, frame->height, rgba, pitch);
        if (st == NX2_CAP_OK && raw_path) {
            size_t n = strlen(path);
            if (n >= NX2_CAP_PATH_MAX)
                n = NX2_CAP_PATH_MAX - 1;
            memcpy(raw_path, path, n);
            raw_path[n] = '\0';
        }
    }
    free(rgba);
    return st;
}

void nx2_cap_fill_pattern(uint8_t *rgba, uint32_t width, uint32_t height, uint32_t pitch)
{
    uint32_t x, y;
    if (!rgba)
        return;
    if (pitch == 0)
        pitch = width * 4u;
    for (y = 0; y < height; y++) {
        uint8_t *row = rgba + (size_t)y * pitch;
        for (x = 0; x < width; x++) {
            row[x * 4 + 0] = (uint8_t)(x * 17u + y * 3u);
            row[x * 4 + 1] = (uint8_t)(y * 13u + 5u);
            row[x * 4 + 2] = (uint8_t)(x ^ y);
            row[x * 4 + 3] = 255;
        }
    }
}

int nx2_cap_check_pattern(const uint8_t *rgba, uint32_t width, uint32_t height, uint32_t pitch)
{
    uint32_t x, y;
    if (!rgba)
        return -1;
    if (pitch == 0)
        pitch = width * 4u;
    for (y = 0; y < height; y++) {
        const uint8_t *row = rgba + (size_t)y * pitch;
        for (x = 0; x < width; x++) {
            if (row[x * 4 + 0] != (uint8_t)(x * 17u + y * 3u) ||
                row[x * 4 + 1] != (uint8_t)(y * 13u + 5u) ||
                row[x * 4 + 2] != (uint8_t)(x ^ y) || row[x * 4 + 3] != 255)
                return -1;
        }
    }
    return 0;
}

int nx2_cap_read_png_rgba(const char *path, uint32_t *width, uint32_t *height, uint8_t *dst,
                          uint32_t dst_bytes)
{
    FILE *fp;
    uint8_t sig[8];
    uint8_t *file = NULL;
    uint8_t *raw = NULL;
    long sz;
    uint32_t off, w = 0, h = 0, y;
    uint8_t *idat = NULL;
    uint32_t idat_len = 0;
    uLong raw_len;
    int rc;

    if (!path || !width || !height || !dst)
        return -1;
    fp = fopen(path, "rb");
    if (!fp)
        return -1;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return -1;
    }
    sz = ftell(fp);
    if (sz < 8 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return -1;
    }
    file = (uint8_t *)malloc((size_t)sz);
    if (!file || fread(file, 1, (size_t)sz, fp) != (size_t)sz) {
        free(file);
        fclose(fp);
        return -1;
    }
    fclose(fp);
    memcpy(sig, file, 8);
    if (sig[0] != 137 || sig[1] != 80) {
        free(file);
        return -1;
    }

    off = 8;
    while (off + 12 <= (uint32_t)sz) {
        uint32_t len = get_be32(file + off);
        const uint8_t *type = file + off + 4;
        const uint8_t *data = file + off + 8;
        if (off + 12 + len > (uint32_t)sz)
            break;
        if (memcmp(type, "IHDR", 4) == 0 && len == 13) {
            w = get_be32(data);
            h = get_be32(data + 4);
            if (data[8] != 8 || data[9] != 6) {
                free(file);
                return -1;
            }
        } else if (memcmp(type, "IDAT", 4) == 0) {
            uint8_t *n = (uint8_t *)realloc(idat, idat_len + len);
            if (!n) {
                free(idat);
                free(file);
                return -1;
            }
            idat = n;
            memcpy(idat + idat_len, data, len);
            idat_len += len;
        } else if (memcmp(type, "IEND", 4) == 0) {
            break;
        }
        off += 12 + len;
    }
    free(file);
    if (!w || !h || !idat || dst_bytes < w * h * 4u) {
        free(idat);
        return -1;
    }
    raw_len = h * (1u + w * 4u);
    raw = (uint8_t *)malloc(raw_len);
    if (!raw) {
        free(idat);
        return -1;
    }
    rc = uncompress(raw, &raw_len, idat, idat_len);
    free(idat);
    if (rc != Z_OK) {
        free(raw);
        return -1;
    }
    for (y = 0; y < h; y++) {
        if (raw[y * (1u + w * 4u)] != 0) {
            free(raw);
            return -1;
        }
        memcpy(dst + (size_t)y * w * 4u, raw + y * (1u + w * 4u) + 1u, w * 4u);
    }
    free(raw);
    *width = w;
    *height = h;
    return 0;
}
