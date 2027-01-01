// Cross-platform C core for PolyCraft 3D (Windows, macOS, Linux):
//  1. Monotonic millisecond clock (`gv_time_ms`)
//  2. Non-destructive in-memory RGBA Texture Bank (KTX2, WebP, PNG/JPEG/BMP/TGA/GIF via stb_image,
//     PNG encoder via stb_image_write, high-quality separable Catmull-Rom / area-box resizer)
//  3. High-speed Z-buffered 3D PBR triangle rasterizer (shaded, textured, wireframe, normals, grid)
//  4. Fast Linear Blend Skinning (`gv_skin_vertices`)

#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#endif

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

// ============================================================================
// 1. Cross-Platform Monotonic Millisecond Clock
// ============================================================================

uint64_t gv_time_ms(void) {
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000l);
#endif
}

// ============================================================================
// 2. Non-Destructive In-Memory Texture Bank (KTX2, WebP, PNG, JPEG, BMP, TGA)
// ============================================================================

typedef struct {
    uint32_t w;
    uint32_t h;
    uint8_t *rgba;
    uint32_t orig_w;
    uint32_t orig_h;
    uint8_t *orig_rgba;
} GvTexture;

#define GV_MAX_TEX 256
static GvTexture g_textures[GV_MAX_TEX];
static int32_t g_tex_count = 0;
static float g_srgb_lut[256];
static int g_srgb_lut_ready = 0;

static void ensure_srgb_lut(void) {
    if (g_srgb_lut_ready) return;
    for (int i = 0; i < 256; i++) {
        float s = (float)i / 255.0f;
        g_srgb_lut[i] = powf(s, 2.2f);
    }
    g_srgb_lut_ready = 1;
}

void gv_tex_clear(void) {
    for (int32_t i = 0; i < g_tex_count; i++) {
        if (g_textures[i].rgba && g_textures[i].rgba != g_textures[i].orig_rgba) {
            free(g_textures[i].rgba);
        }
        free(g_textures[i].orig_rgba);
        g_textures[i].rgba = NULL;
        g_textures[i].orig_rgba = NULL;
        g_textures[i].w = 0;
        g_textures[i].h = 0;
        g_textures[i].orig_w = 0;
        g_textures[i].orig_h = 0;
    }
    g_tex_count = 0;
}

static int32_t gv_tex_store_new(uint32_t w, uint32_t h, uint8_t *rgba) {
    int32_t slot = g_tex_count++;
    g_textures[slot].w = w;
    g_textures[slot].h = h;
    g_textures[slot].rgba = rgba;
    g_textures[slot].orig_w = w;
    g_textures[slot].orig_h = h;
    g_textures[slot].orig_rgba = rgba;
    return slot;
}

extern uint8_t *gv_ktx2_decode_rgba(const uint8_t *data, size_t len, uint32_t *out_w, uint32_t *out_h);
extern uint8_t *gv_webp_decode_rgba(const uint8_t *data, size_t len, uint32_t *out_w, uint32_t *out_h);

int32_t gv_tex_add_encoded(const uint8_t *data, size_t len) {
    if (!data || len == 0 || g_tex_count >= GV_MAX_TEX) return -1;
    ensure_srgb_lut();

    // 1. KTX2 / Basis Universal (KHR_texture_basisu: ETC1S + UASTC + Zstd)
    if (len >= 12 &&
        data[0] == 0xAB && data[1] == 'K' && data[2] == 'T' && data[3] == 'X' &&
        data[4] == ' ' && data[5] == '2' && data[6] == '0' && data[7] == 0xBB) {
        uint32_t kw = 0, kh = 0;
        uint8_t *krgba = gv_ktx2_decode_rgba(data, len, &kw, &kh);
        if (krgba && kw > 0 && kh > 0) return gv_tex_store_new(kw, kh, krgba);
        return -1;
    }

    // 2. WebP (EXT_texture_webp via static libwebpdecoder)
    if (len >= 12 &&
        data[0] == 'R' && data[1] == 'I' && data[2] == 'F' && data[3] == 'F' &&
        data[8] == 'W' && data[9] == 'E' && data[10] == 'B' && data[11] == 'P') {
        uint32_t ww = 0, wh = 0;
        uint8_t *wrgba = gv_webp_decode_rgba(data, len, &ww, &wh);
        if (wrgba && ww > 0 && wh > 0) return gv_tex_store_new(ww, wh, wrgba);
        return -1;
    }

    // 3. PNG / JPEG / BMP / TGA / GIF / PSD via portable stb_image
    int w = 0, h = 0, comp = 0;
    stbi_uc *decoded = stbi_load_from_memory(data, (int)len, &w, &h, &comp, 4);
    if (!decoded || w <= 0 || h <= 0 || w > 8192 || h > 8192) {
        if (decoded) stbi_image_free(decoded);
        return -1;
    }
    return gv_tex_store_new((uint32_t)w, (uint32_t)h, (uint8_t *)decoded);
}

int32_t gv_tex_count(void) {
    return g_tex_count;
}

int32_t gv_tex_get_info(int32_t slot, uint32_t *out_info, size_t info_len) {
    if (slot < 0 || slot >= g_tex_count || !out_info || info_len < 4) return 0;
    out_info[0] = g_textures[slot].w;
    out_info[1] = g_textures[slot].h;
    out_info[2] = g_textures[slot].orig_w;
    out_info[3] = g_textures[slot].orig_h;
    return 1;
}

// Mitchell-Netravali cubic kernel (B=1/3, C=1/3): crisp & ringing-free for both downscale & upscale
static inline float mitchell_weight(float x) {
    x = fabsf(x);
    if (x < 1.0f) return ((7.0f * x - 12.0f) * x * x + 16.0f / 3.0f) / 6.0f;
    if (x < 2.0f) return (((-7.0f / 3.0f * x + 12.0f) * x - 20.0f) * x + 32.0f / 3.0f) / 6.0f;
    return 0.0f;
}

static uint8_t *gv_resize_rgba_hq(
    const uint8_t *src, uint32_t sw, uint32_t sh,
    uint32_t dw, uint32_t dh
) {
    float *tmp = (float *)malloc((size_t)dw * (size_t)sh * 4u * sizeof(float));
    uint8_t *dst = (uint8_t *)malloc((size_t)dw * (size_t)dh * 4u);
    if (!tmp || !dst) {
        free(tmp);
        free(dst);
        return NULL;
    }

    // Pass 1: Horizontal resample (sw x sh) -> (dw x sh)
    float scale_x = (float)sw / (float)dw;
    float filt_x = (scale_x > 1.0f) ? scale_x : 1.0f;
    float rad_x = 2.0f * filt_x;
    for (uint32_t x = 0; x < dw; x++) {
        float cx = ((float)x + 0.5f) * scale_x - 0.5f;
        int x0 = (int)floorf(cx - rad_x);
        int x1 = (int)ceilf(cx + rad_x);
        if (x0 < 0) x0 = 0;
        if (x1 >= (int)sw) x1 = (int)sw - 1;
        float wsum = 0.0f;
        for (int sx = x0; sx <= x1; sx++) wsum += mitchell_weight(((float)sx - cx) / filt_x);
        float inv_w = (wsum > 1e-6f) ? (1.0f / wsum) : 1.0f;
        for (uint32_t y = 0; y < sh; y++) {
            const uint8_t *srow = src + (size_t)y * (size_t)sw * 4u;
            float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int sx = x0; sx <= x1; sx++) {
                float w = mitchell_weight(((float)sx - cx) / filt_x) * inv_w;
                const uint8_t *p = srow + (size_t)sx * 4u;
                acc[0] += (float)p[0] * w;
                acc[1] += (float)p[1] * w;
                acc[2] += (float)p[2] * w;
                acc[3] += (float)p[3] * w;
            }
            float *d = tmp + ((size_t)y * (size_t)dw + (size_t)x) * 4u;
            d[0] = acc[0]; d[1] = acc[1]; d[2] = acc[2]; d[3] = acc[3];
        }
    }

    // Pass 2: Vertical resample (dw x sh) -> (dw x dh)
    float scale_y = (float)sh / (float)dh;
    float filt_y = (scale_y > 1.0f) ? scale_y : 1.0f;
    float rad_y = 2.0f * filt_y;
    for (uint32_t y = 0; y < dh; y++) {
        float cy = ((float)y + 0.5f) * scale_y - 0.5f;
        int y0 = (int)floorf(cy - rad_y);
        int y1 = (int)ceilf(cy + rad_y);
        if (y0 < 0) y0 = 0;
        if (y1 >= (int)sh) y1 = (int)sh - 1;
        float wsum = 0.0f;
        for (int sy = y0; sy <= y1; sy++) wsum += mitchell_weight(((float)sy - cy) / filt_y);
        float inv_w = (wsum > 1e-6f) ? (1.0f / wsum) : 1.0f;
        uint8_t *drow = dst + (size_t)y * (size_t)dw * 4u;
        for (uint32_t x = 0; x < dw; x++) {
            float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int sy = y0; sy <= y1; sy++) {
                float w = mitchell_weight(((float)sy - cy) / filt_y) * inv_w;
                const float *p = tmp + ((size_t)sy * (size_t)dw + (size_t)x) * 4u;
                acc[0] += p[0] * w;
                acc[1] += p[1] * w;
                acc[2] += p[2] * w;
                acc[3] += p[3] * w;
            }
            for (int c = 0; c < 4; c++) {
                int v = (int)(acc[c] + 0.5f);
                drow[x * 4u + (size_t)c] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
            }
        }
    }

    free(tmp);
    return dst;
}

// mode: 0 = Original, 1 = MaxDim downscale cap (preserve aspect), 2 = Half (50%), 3 = Exact MaxDim (allow upscale)
int32_t gv_tex_resize_slot(int32_t slot, int32_t max_dim, int32_t mode) {
    if (slot < 0 || slot >= g_tex_count) return 0;
    GvTexture *tex = &g_textures[slot];
    if (!tex->orig_rgba || tex->orig_w == 0 || tex->orig_h == 0) return 0;

    uint32_t nw = tex->orig_w;
    uint32_t nh = tex->orig_h;
    uint32_t cur_max = (tex->orig_w > tex->orig_h) ? tex->orig_w : tex->orig_h;

    if (mode == 0) {
        nw = tex->orig_w;
        nh = tex->orig_h;
    } else if (mode == 2) {
        nw = (tex->orig_w > 1u) ? (tex->orig_w / 2u) : 1u;
        nh = (tex->orig_h > 1u) ? (tex->orig_h / 2u) : 1u;
    } else if (mode == 1) {
        if (max_dim > 0 && cur_max > (uint32_t)max_dim) {
            double sc = (double)max_dim / (double)cur_max;
            nw = (uint32_t)llround((double)tex->orig_w * sc);
            nh = (uint32_t)llround((double)tex->orig_h * sc);
            if (nw < 1u) nw = 1u;
            if (nh < 1u) nh = 1u;
        }
    } else if (mode == 3) {
        if (max_dim > 0 && max_dim <= 4096) {
            double sc = (double)max_dim / (double)cur_max;
            nw = (uint32_t)llround((double)tex->orig_w * sc);
            nh = (uint32_t)llround((double)tex->orig_h * sc);
            if (nw < 1u) nw = 1u;
            if (nh < 1u) nh = 1u;
        }
    }

    if (nw == tex->orig_w && nh == tex->orig_h) {
        if (tex->rgba && tex->rgba != tex->orig_rgba) free(tex->rgba);
        tex->rgba = tex->orig_rgba;
        tex->w = tex->orig_w;
        tex->h = tex->orig_h;
        return 1;
    }

    uint8_t *resized = gv_resize_rgba_hq(tex->orig_rgba, tex->orig_w, tex->orig_h, nw, nh);
    if (!resized) return 0;

    if (tex->rgba && tex->rgba != tex->orig_rgba) free(tex->rgba);
    tex->rgba = resized;
    tex->w = nw;
    tex->h = nh;
    return 1;
}

int32_t gv_tex_resize_all(int32_t max_dim, int32_t mode) {
    int32_t ok_n = 0;
    for (int32_t i = 0; i < g_tex_count; i++) {
        if (gv_tex_resize_slot(i, max_dim, mode)) ok_n++;
    }
    return ok_n;
}

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
    int oom;
} PngMemBuf;

static void png_mem_write_cb(void *ctx, void *data, int size) {
    PngMemBuf *b = (PngMemBuf *)ctx;
    if (b->oom || size <= 0) return;
    size_t need = b->len + (size_t)size;
    if (need > b->cap) {
        size_t ncap = b->cap ? b->cap * 2u : 65536u;
        while (ncap < need) ncap *= 2u;
        uint8_t *nb = (uint8_t *)realloc(b->data, ncap);
        if (!nb) { b->oom = 1; return; }
        b->data = nb;
        b->cap = ncap;
    }
    memcpy(b->data + b->len, data, (size_t)size);
    b->len += (size_t)size;
}

int32_t gv_tex_encode_png(int32_t slot, uint8_t **out_buf, size_t *out_len) {
    if (out_buf) *out_buf = NULL;
    if (out_len) *out_len = 0;
    if (slot < 0 || slot >= g_tex_count) return 0;
    const GvTexture *tex = &g_textures[slot];
    if (!tex->rgba || tex->w == 0 || tex->h == 0) return 0;

    PngMemBuf mb = {NULL, 0, 0, 0};
    int ok = stbi_write_png_to_func(png_mem_write_cb, &mb, (int)tex->w, (int)tex->h, 4, tex->rgba, (int)(tex->w * 4u));
    if (!ok || mb.oom || !mb.data || mb.len == 0) {
        free(mb.data);
        return 0;
    }
    if (out_buf) *out_buf = mb.data;
    if (out_len) *out_len = mb.len;
    return 1;
}

// ============================================================================
// 3. High-Speed Z-Buffered 3D Software Renderer (Textured PBR + Grid + Modes)
// ============================================================================

static float *g_zbuf = NULL;
static size_t g_zbuf_cap = 0;

static inline float clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

static inline uint8_t to_srgb_u8(float lin) {
    if (lin <= 0.0f) return 0u;
    if (lin >= 1.0f) return 255u;
    float mapped = (lin * (2.51f * lin + 0.03f)) / (lin * (2.43f * lin + 0.59f) + 0.14f);
    mapped = clampf(mapped, 0.0f, 1.0f);
    float s = powf(mapped, 1.0f / 2.2f);
    int v = (int)(s * 255.0f + 0.5f);
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static inline void put_pixel_depth(
    uint8_t *rgba, float *zbuf, int w, int h, int x, int y, float z,
    uint8_t r, uint8_t g, uint8_t b
) {
    if (x < 0 || x >= w || y < 0 || y >= h) return;
    size_t idx = (size_t)y * (size_t)w + (size_t)x;
    if (z < zbuf[idx]) {
        zbuf[idx] = z;
        uint8_t *p = rgba + idx * 4u;
        p[0] = r; p[1] = g; p[2] = b; p[3] = 255u;
    }
}

static void draw_line_3d(
    uint8_t *rgba, float *zbuf, int w, int h,
    const float vp[16],
    float ax, float ay, float az,
    float bx, float by, float bz,
    uint8_t r, uint8_t g, uint8_t b
) {
    float c0x = vp[0]*ax + vp[4]*ay + vp[8]*az  + vp[12];
    float c0y = vp[1]*ax + vp[5]*ay + vp[9]*az  + vp[13];
    float c0z = vp[2]*ax + vp[6]*ay + vp[10]*az + vp[14];
    float c0w = vp[3]*ax + vp[7]*ay + vp[11]*az + vp[15];

    float c1x = vp[0]*bx + vp[4]*by + vp[8]*bz  + vp[12];
    float c1y = vp[1]*bx + vp[5]*by + vp[9]*bz  + vp[13];
    float c1z = vp[2]*bx + vp[6]*by + vp[10]*bz + vp[14];
    float c1w = vp[3]*bx + vp[7]*by + vp[11]*bz + vp[15];

    const float eps = 0.05f;
    if (c0w < eps && c1w < eps) return;
    if (c0w < eps) {
        float t = (eps - c0w) / (c1w - c0w);
        c0x += (c1x - c0x) * t; c0y += (c1y - c0y) * t;
        c0z += (c1z - c0z) * t; c0w = eps;
    } else if (c1w < eps) {
        float t = (eps - c1w) / (c0w - c1w);
        c1x += (c0x - c1x) * t; c1y += (c0y - c1y) * t;
        c1z += (c0z - c1z) * t; c1w = eps;
    }

    float inv0 = 1.0f / c0w, inv1 = 1.0f / c1w;
    float x0 = (c0x * inv0 * 0.5f + 0.5f) * (float)w;
    float y0 = (0.5f - c0y * inv0 * 0.5f) * (float)h;
    float z0 = c0z * inv0;
    float x1 = (c1x * inv1 * 0.5f + 0.5f) * (float)w;
    float y1 = (0.5f - c1y * inv1 * 0.5f) * (float)h;
    float z1 = c1z * inv1;

    if ((x0 < -4.0f && x1 < -4.0f) || (x0 > (float)w + 4.0f && x1 > (float)w + 4.0f)) return;
    if ((y0 < -4.0f && y1 < -4.0f) || (y0 > (float)h + 4.0f && y1 > (float)h + 4.0f)) return;

    float dx = x1 - x0, dy = y1 - y0;
    float steps = fabsf(dx) > fabsf(dy) ? fabsf(dx) : fabsf(dy);
    if (steps < 1.0f) {
        put_pixel_depth(rgba, zbuf, w, h, (int)x0, (int)y0, z0 - 0.0002f, r, g, b);
        return;
    }
    int n = (int)steps;
    if (n > 2400) n = 2400;
    float ix = dx / (float)n, iy = dy / (float)n, iz = (z1 - z0) / (float)n;
    float x = x0, y = y0, z = z0;
    for (int i = 0; i <= n; i++) {
        put_pixel_depth(rgba, zbuf, w, h, (int)x, (int)y, z - 0.0002f, r, g, b);
        x += ix; y += iy; z += iz;
    }
}

static void build_look_proj(
    float out_vp[16],
    float ex, float ey, float ez,
    float tx, float ty, float tz,
    float fov_deg, float aspect, float znear, float zfar
) {
    float fx = tx - ex, fy = ty - ey, fz = tz - ez;
    float fl = sqrtf(fx*fx + fy*fy + fz*fz);
    if (fl < 1e-6f) { fx = 0.0f; fy = 0.0f; fz = -1.0f; fl = 1.0f; }
    fx /= fl; fy /= fl; fz /= fl;

    float rx = -fz, ry = 0.0f, rz = fx;
    float rl = sqrtf(rx*rx + rz*rz);
    if (rl < 1e-5f) { rx = 1.0f; ry = 0.0f; rz = 0.0f; rl = 1.0f; }
    rx /= rl; rz /= rl;

    float ux = ry*fz - rz*fy;
    float uy = rz*fx - rx*fz;
    float uz = rx*fy - ry*fx;

    float f = 1.0f / tanf(fov_deg * 0.5f * 3.1415926535f / 180.0f);
    float a = f / aspect;
    float b = f;
    float nf = 1.0f / (znear - zfar);
    float c = (zfar + znear) * nf;
    float d = (2.0f * zfar * znear) * nf;

    float vx0 = rx,  vx1 = ux,  vx2 = -fx;
    float vy0 = ry,  vy1 = uy,  vy2 = -fy;
    float vz0 = rz,  vz1 = uz,  vz2 = -fz;
    float vt0 = -(rx*ex + ry*ey + rz*ez);
    float vt1 = -(ux*ex + uy*ey + uz*ez);
    float vt2 =  (fx*ex + fy*ey + fz*ez);

    out_vp[0]  = a * vx0; out_vp[1]  = b * vx1; out_vp[2]  = c * vx2; out_vp[3]  = -vx2;
    out_vp[4]  = a * vy0; out_vp[5]  = b * vy1; out_vp[6]  = c * vy2; out_vp[7]  = -vy2;
    out_vp[8]  = a * vz0; out_vp[9]  = b * vz1; out_vp[10] = c * vz2; out_vp[11] = -vz2;
    out_vp[12] = a * vt0; out_vp[13] = b * vt1; out_vp[14] = c * vt2 + d; out_vp[15] = -vt2;
}

void gv_render_mesh(
    const float *positions, size_t pos_len,
    const float *normals, size_t norm_len,
    const float *uvs, size_t uv_len,
    const uint32_t *indices, size_t idx_len,
    const uint32_t *tri_mats, size_t tri_mat_len,
    const float *mat_data, size_t mat_data_len,
    const int32_t *mat_tex, size_t mat_tex_len,
    float ex, float ey, float ez,
    float tx, float ty, float tz,
    float grid_scale,
    int32_t mode,
    int32_t show_grid,
    int32_t width,
    int32_t height,
    uint8_t *out_rgba, size_t out_len
) {
    if (width <= 0 || height <= 0 || out_rgba == NULL) return;
    size_t npix = (size_t)width * (size_t)height;
    if (out_len < npix * 4u) return;
    ensure_srgb_lut();

    if (g_zbuf_cap < npix) {
        free(g_zbuf);
        g_zbuf = (float *)malloc(npix * sizeof(float));
        g_zbuf_cap = g_zbuf ? npix : 0;
    }
    if (!g_zbuf) return;

    for (int y = 0; y < height; y++) {
        float t = (float)y / (float)(height > 1 ? height - 1 : 1);
        uint8_t br = (uint8_t)(24.0f - t * 11.0f);
        uint8_t bg = (uint8_t)(29.0f - t * 13.0f);
        uint8_t bb = (uint8_t)(38.0f - t * 16.0f);
        uint8_t *row = out_rgba + (size_t)y * (size_t)width * 4u;
        float *zrow = g_zbuf + (size_t)y * (size_t)width;
        for (int x = 0; x < width; x++) {
            row[x * 4 + 0] = br;
            row[x * 4 + 1] = bg;
            row[x * 4 + 2] = bb;
            row[x * 4 + 3] = 255u;
            zrow[x] = 2.0f;
        }
    }

    float dist = sqrtf((ex - tx)*(ex - tx) + (ey - ty)*(ey - ty) + (ez - tz)*(ez - tz));
    if (dist < 0.01f) dist = 1.0f;
    float znear = dist * 0.005f;
    if (znear < 0.01f) znear = 0.01f;
    float zfar = dist * 40.0f;
    if (zfar < znear + 100.0f) zfar = znear + 100.0f;

    float vp[16];
    build_look_proj(vp, ex, ey, ez, tx, ty, tz, 42.0f, (float)width / (float)height, znear, zfar);

    if (show_grid) {
        float step = grid_scale > 0.01f ? grid_scale : 1.0f;
        int half = 12;
        float extent = step * (float)half;
        for (int i = -half; i <= half; i++) {
            float p = (float)i * step;
            if (i == 0) {
                draw_line_3d(out_rgba, g_zbuf, width, height, vp, -extent, 0.0f, 0.0f, extent, 0.0f, 0.0f, 168, 64, 64);
                draw_line_3d(out_rgba, g_zbuf, width, height, vp, 0.0f, 0.0f, -extent, 0.0f, 0.0f, extent, 64, 108, 176);
            } else {
                uint8_t c = (i % 4 == 0) ? 58u : 40u;
                uint8_t cb = (i % 4 == 0) ? 72u : 50u;
                draw_line_3d(out_rgba, g_zbuf, width, height, vp, -extent, 0.0f, p, extent, 0.0f, p, c, c + 4u, cb);
                draw_line_3d(out_rgba, g_zbuf, width, height, vp, p, 0.0f, -extent, p, 0.0f, extent, c, c + 4u, cb);
            }
        }
    }

    if (positions == NULL || indices == NULL || idx_len < 3) return;
    size_t vcount = pos_len / 3u;
    size_t ncount = norm_len / 3u;
    size_t uvcount = uv_len / 2u;
    size_t tcount = idx_len / 3u;
    size_t mcount = mat_data_len / 8u;

    const float lk_x = 0.56f, lk_y = 0.72f, lk_z = 0.41f;
    const float lf_x = -0.62f, lf_y = 0.36f, lf_z = -0.69f;

    for (size_t ti = 0; ti < tcount; ti++) {
        uint32_t i0 = indices[ti * 3 + 0];
        uint32_t i1 = indices[ti * 3 + 1];
        uint32_t i2 = indices[ti * 3 + 2];
        if (i0 >= vcount || i1 >= vcount || i2 >= vcount) continue;

        float x0 = positions[i0*3+0], y0 = positions[i0*3+1], z0 = positions[i0*3+2];
        float x1 = positions[i1*3+0], y1 = positions[i1*3+1], z1 = positions[i1*3+2];
        float x2 = positions[i2*3+0], y2 = positions[i2*3+1], z2 = positions[i2*3+2];

        float c0x = vp[0]*x0 + vp[4]*y0 + vp[8]*z0  + vp[12];
        float c0y = vp[1]*x0 + vp[5]*y0 + vp[9]*z0  + vp[13];
        float c0z = vp[2]*x0 + vp[6]*y0 + vp[10]*z0 + vp[14];
        float c0w = vp[3]*x0 + vp[7]*y0 + vp[11]*z0 + vp[15];

        float c1x = vp[0]*x1 + vp[4]*y1 + vp[8]*z1  + vp[12];
        float c1y = vp[1]*x1 + vp[5]*y1 + vp[9]*z1  + vp[13];
        float c1z = vp[2]*x1 + vp[6]*y1 + vp[10]*z1 + vp[14];
        float c1w = vp[3]*x1 + vp[7]*y1 + vp[11]*z1 + vp[15];

        float c2x = vp[0]*x2 + vp[4]*y2 + vp[8]*z2  + vp[12];
        float c2y = vp[1]*x2 + vp[5]*y2 + vp[9]*z2  + vp[13];
        float c2z = vp[2]*x2 + vp[6]*y2 + vp[10]*z2 + vp[14];
        float c2w = vp[3]*x2 + vp[7]*y2 + vp[11]*z2 + vp[15];

        if (c0w <= znear || c1w <= znear || c2w <= znear) continue;

        float iw0 = 1.0f / c0w, iw1 = 1.0f / c1w, iw2 = 1.0f / c2w;
        float sx0 = (c0x * iw0 * 0.5f + 0.5f) * (float)width;
        float sy0 = (0.5f - c0y * iw0 * 0.5f) * (float)height;
        float sz0 = c0z * iw0;

        float sx1 = (c1x * iw1 * 0.5f + 0.5f) * (float)width;
        float sy1 = (0.5f - c1y * iw1 * 0.5f) * (float)height;
        float sz1 = c1z * iw1;

        float sx2 = (c2x * iw2 * 0.5f + 0.5f) * (float)width;
        float sy2 = (0.5f - c2y * iw2 * 0.5f) * (float)height;
        float sz2 = c2z * iw2;

        if (mode == 1) {
            draw_line_3d(out_rgba, g_zbuf, width, height, vp, x0, y0, z0, x1, y1, z1, 110, 200, 255);
            draw_line_3d(out_rgba, g_zbuf, width, height, vp, x1, y1, z1, x2, y2, z2, 110, 200, 255);
            draw_line_3d(out_rgba, g_zbuf, width, height, vp, x2, y2, z2, x0, y0, z0, 110, 200, 255);
            continue;
        }

        float minxf = sx0 < sx1 ? (sx0 < sx2 ? sx0 : sx2) : (sx1 < sx2 ? sx1 : sx2);
        float maxxf = sx0 > sx1 ? (sx0 > sx2 ? sx0 : sx2) : (sx1 > sx2 ? sx1 : sx2);
        float minyf = sy0 < sy1 ? (sy0 < sy2 ? sy0 : sy2) : (sy1 < sy2 ? sy1 : sy2);
        float maxyf = sy0 > sy1 ? (sy0 > sy2 ? sy0 : sy2) : (sy1 > sy2 ? sy1 : sy2);

        if (maxxf < 0.0f || minxf >= (float)width || maxyf < 0.0f || minyf >= (float)height) continue;

        float area = (sx1 - sx0) * (sy2 - sy0) - (sx2 - sx0) * (sy1 - sy0);
        if (fabsf(area) < 0.05f) continue;

        float nx, ny, nz;
        if (normals != NULL && i0 < ncount && i1 < ncount && i2 < ncount) {
            nx = normals[i0*3+0] + normals[i1*3+0] + normals[i2*3+0];
            ny = normals[i0*3+1] + normals[i1*3+1] + normals[i2*3+1];
            nz = normals[i0*3+2] + normals[i1*3+2] + normals[i2*3+2];
        } else {
            float e1x = x1 - x0, e1y = y1 - y0, e1z = z1 - z0;
            float e2x = x2 - x0, e2y = y2 - y0, e2z = z2 - z0;
            nx = e1y*e2z - e1z*e2y;
            ny = e1z*e2x - e1x*e2z;
            nz = e1x*e2y - e1y*e2x;
        }
        float nl = sqrtf(nx*nx + ny*ny + nz*nz);
        if (nl > 1e-6f) { nx /= nl; ny /= nl; nz /= nl; }
        else { nx = 0.0f; ny = 1.0f; nz = 0.0f; }

        float cx = (x0 + x1 + x2) * (1.0f / 3.0f);
        float cy = (y0 + y1 + y2) * (1.0f / 3.0f);
        float cz = (z0 + z1 + z2) * (1.0f / 3.0f);
        float vx = ex - cx, vy = ey - cy, vz = ez - cz;
        float vl = sqrtf(vx*vx + vy*vy + vz*vz);
        if (vl > 1e-6f) { vx /= vl; vy /= vl; vz /= vl; }

        float ndotv = nx*vx + ny*vy + nz*vz;
        if (ndotv < 0.0f) { nx = -nx; ny = -ny; nz = -nz; ndotv = -ndotv; }

        float base_r = 0.72f, base_g = 0.74f, base_b = 0.78f;
        float metallic = 0.0f, roughness = 0.5f;
        float em_r = 0.0f, em_g = 0.0f, em_b = 0.0f;
        const GvTexture *tex = NULL;

        if (tri_mats != NULL && ti < tri_mat_len && mat_data != NULL) {
            uint32_t mid = tri_mats[ti];
            if (mid < mcount) {
                const float *m = mat_data + (size_t)mid * 8u;
                base_r = m[0]; base_g = m[1]; base_b = m[2];
                metallic = clampf(m[3], 0.0f, 1.0f);
                roughness = clampf(m[4], 0.05f, 1.0f);
                em_r = m[5]; em_g = m[6]; em_b = m[7];
            }
            if (mode == 0 && mat_tex != NULL && mid < mat_tex_len && uvs != NULL &&
                i0 < uvcount && i1 < uvcount && i2 < uvcount) {
                int32_t tid = mat_tex[mid];
                if (tid >= 0 && tid < g_tex_count && g_textures[tid].rgba != NULL) {
                    tex = &g_textures[tid];
                }
            }
        }

        float ndl_k = nx*lk_x + ny*lk_y + nz*lk_z;
        if (ndl_k < 0.0f) ndl_k = 0.0f;
        float ndl_f = nx*lf_x + ny*lf_y + nz*lf_z;
        if (ndl_f < 0.0f) ndl_f = 0.0f;

        float hx = lk_x + vx, hy = lk_y + vy, hz = lk_z + vz;
        float hl = sqrtf(hx*hx + hy*hy + hz*hz);
        float spec = 0.0f;
        if (hl > 1e-6f && ndl_k > 0.0f) {
            float ndh = clampf((nx*hx + ny*hy + nz*hz) / hl, 0.0f, 1.0f);
            float shininess = 4.0f + (1.0f - roughness) * (1.0f - roughness) * 96.0f;
            spec = powf(ndh, shininess) * (0.25f + 0.85f * (1.0f - roughness));
        }

        float hemi = ny * 0.5f + 0.5f;
        float amb_r = 0.16f + hemi * 0.20f;
        float amb_g = 0.18f + hemi * 0.22f;
        float amb_b = 0.22f + hemi * 0.28f;

        float fresnel = powf(clampf(1.0f - ndotv, 0.0f, 1.0f), 3.0f);
        float diff_scale = 1.0f - metallic * 0.72f;
        float light_r = diff_scale * (amb_r + ndl_k * 1.15f + ndl_f * 0.36f);
        float light_g = diff_scale * (amb_g + ndl_k * 1.12f + ndl_f * 0.40f);
        float light_b = diff_scale * (amb_b + ndl_k * 1.05f + ndl_f * 0.48f);

        float spec_mul_r = spec * 1.35f + amb_r * (0.35f + 0.9f * metallic);
        float spec_mul_g = spec * 1.32f + amb_g * (0.35f + 0.9f * metallic);
        float spec_mul_b = spec * 1.25f + amb_b * (0.35f + 0.9f * metallic);

        float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f, u2 = 0.0f, v2 = 0.0f;
        if (tex) {
            u0 = uvs[i0*2+0] * iw0; v0 = uvs[i0*2+1] * iw0;
            u1 = uvs[i1*2+0] * iw1; v1 = uvs[i1*2+1] * iw1;
            u2 = uvs[i2*2+0] * iw2; v2 = uvs[i2*2+1] * iw2;
        }

        if (area < 0.0f) {
            float t;
            t = sx1; sx1 = sx2; sx2 = t;
            t = sy1; sy1 = sy2; sy2 = t;
            t = sz1; sz1 = sz2; sz2 = t;
            t = iw1; iw1 = iw2; iw2 = t;
            t = u1;  u1  = u2;  u2  = t;
            t = v1;  v1  = v2;  v2  = t;
            area = -area;
        }
        float inv_area = 1.0f / area;

        int x_min = (int)floorf(minxf); if (x_min < 0) x_min = 0;
        int x_max = (int)ceilf(maxxf);  if (x_max >= width) x_max = width - 1;
        int y_min = (int)floorf(minyf); if (y_min < 0) y_min = 0;
        int y_max = (int)ceilf(maxyf);  if (y_max >= height) y_max = height - 1;

        float a12 = sy1 - sy2, b12 = sx2 - sx1;
        float a20 = sy2 - sy0, b20 = sx0 - sx2;
        float a01 = sy0 - sy1, b01 = sx1 - sx0;

        float px0 = (float)x_min + 0.5f;
        float py0 = (float)y_min + 0.5f;
        float w0_row = (sx2 - sx1) * (py0 - sy1) - (sy2 - sy1) * (px0 - sx1);
        float w1_row = (sx0 - sx2) * (py0 - sy2) - (sy0 - sy2) * (px0 - sx2);
        float w2_row = (sx1 - sx0) * (py0 - sy0) - (sy1 - sy0) * (px0 - sx0);

        if (tex) {
            uint32_t tw = tex->w, th = tex->h;
            const uint8_t *tr = tex->rgba;
            float twf = (float)tw, thf = (float)th;

            for (int y = y_min; y <= y_max; y++) {
                float w0 = w0_row, w1 = w1_row, w2 = w2_row;
                uint8_t *row = out_rgba + (size_t)y * (size_t)width * 4u;
                float *zrow = g_zbuf + (size_t)y * (size_t)width;
                for (int x = x_min; x <= x_max; x++) {
                    if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                        float z = (w0 * sz0 + w1 * sz1 + w2 * sz2) * inv_area;
                        if (z < zrow[x] && z >= -1.0f && z <= 1.0f) {
                            zrow[x] = z;
                            float iw = (w0 * iw0 + w1 * iw1 + w2 * iw2) * inv_area;
                            float u = ((w0 * u0 + w1 * u1 + w2 * u2) * inv_area) / iw;
                            float v = ((w0 * v0 + w1 * v1 + w2 * v2) * inv_area) / iw;
                            u = u - floorf(u);
                            v = v - floorf(v);
                            uint32_t tx_i = (uint32_t)(u * twf); if (tx_i >= tw) tx_i = tw - 1u;
                            uint32_t ty_i = (uint32_t)(v * thf); if (ty_i >= th) ty_i = th - 1u;
                            const uint8_t *tp = tr + ((size_t)ty_i * (size_t)tw + (size_t)tx_i) * 4u;
                            float ar = base_r * g_srgb_lut[tp[0]];
                            float ag = base_g * g_srgb_lut[tp[1]];
                            float ab = base_b * g_srgb_lut[tp[2]];

                            float f0_r = 0.04f + (ar - 0.04f) * metallic;
                            float f0_g = 0.04f + (ag - 0.04f) * metallic;
                            float f0_b = 0.04f + (ab - 0.04f) * metallic;

                            float lr = ar * light_r + (f0_r + (1.0f - f0_r) * fresnel * 0.35f) * spec_mul_r + em_r;
                            float lg = ag * light_g + (f0_g + (1.0f - f0_g) * fresnel * 0.35f) * spec_mul_g + em_g;
                            float lb = ab * light_b + (f0_b + (1.0f - f0_b) * fresnel * 0.35f) * spec_mul_b + em_b;

                            row[x * 4 + 0] = to_srgb_u8(lr);
                            row[x * 4 + 1] = to_srgb_u8(lg);
                            row[x * 4 + 2] = to_srgb_u8(lb);
                            row[x * 4 + 3] = 255u;
                        }
                    }
                    w0 += a12; w1 += a20; w2 += a01;
                }
                w0_row += b12; w1_row += b20; w2_row += b01;
            }
        } else {
            uint8_t pr, pg, pb;
            if (mode == 2) {
                pr = (uint8_t)clampf((nx * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f);
                pg = (uint8_t)clampf((ny * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f);
                pb = (uint8_t)clampf((nz * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f);
            } else {
                float f0_r = 0.04f + (base_r - 0.04f) * metallic;
                float f0_g = 0.04f + (base_g - 0.04f) * metallic;
                float f0_b = 0.04f + (base_b - 0.04f) * metallic;

                float lr = base_r * light_r + (f0_r + (1.0f - f0_r) * fresnel * 0.35f) * spec_mul_r + em_r;
                float lg = base_g * light_g + (f0_g + (1.0f - f0_g) * fresnel * 0.35f) * spec_mul_g + em_g;
                float lb = base_b * light_b + (f0_b + (1.0f - f0_b) * fresnel * 0.35f) * spec_mul_b + em_b;

                pr = to_srgb_u8(lr);
                pg = to_srgb_u8(lg);
                pb = to_srgb_u8(lb);
            }

            for (int y = y_min; y <= y_max; y++) {
                float w0 = w0_row, w1 = w1_row, w2 = w2_row;
                uint8_t *row = out_rgba + (size_t)y * (size_t)width * 4u;
                float *zrow = g_zbuf + (size_t)y * (size_t)width;
                for (int x = x_min; x <= x_max; x++) {
                    if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                        float z = (w0 * sz0 + w1 * sz1 + w2 * sz2) * inv_area;
                        if (z < zrow[x] && z >= -1.0f && z <= 1.0f) {
                            zrow[x] = z;
                            row[x * 4 + 0] = pr;
                            row[x * 4 + 1] = pg;
                            row[x * 4 + 2] = pb;
                            row[x * 4 + 3] = 255u;
                        }
                    }
                    w0 += a12; w1 += a20; w2 += a01;
                }
                w0_row += b12; w1_row += b20; w2_row += b01;
            }
        }
    }
}

// ============================================================================
// 4. Linear Blend Skinning & Rigid Node Transform
// ============================================================================

void gv_skin_vertices(
    const float *rest_pos, size_t pos_len,
    const float *rest_norm, size_t norm_len,
    const uint16_t *joints, size_t joints_len,
    const float *weights, size_t weights_len,
    const uint32_t *vert_node, size_t vn_len,
    const int32_t *vert_skin_base, size_t vs_len,
    const float *node_mats, size_t nm_len,
    const float *joint_mats, size_t jm_len,
    float *out_pos, size_t out_pos_len,
    float *out_norm, size_t out_norm_len
) {
    size_t vcount = pos_len / 3u;
    if (out_pos_len < vcount * 3u || out_norm_len < vcount * 3u) return;
    size_t n_nodes = nm_len / 16u;
    size_t n_joints = jm_len / 16u;

    for (size_t v = 0; v < vcount; v++) {
        float px = rest_pos[v * 3u + 0u];
        float py = rest_pos[v * 3u + 1u];
        float pz = rest_pos[v * 3u + 2u];
        float nx = (v * 3u + 2u < norm_len) ? rest_norm[v * 3u + 0u] : 0.0f;
        float ny = (v * 3u + 2u < norm_len) ? rest_norm[v * 3u + 1u] : 1.0f;
        float nz = (v * 3u + 2u < norm_len) ? rest_norm[v * 3u + 2u] : 0.0f;

        float m[16];
        int32_t sbase = (v < vs_len) ? vert_skin_base[v] : -1;
        if (sbase >= 0 && v * 4u + 3u < joints_len && v * 4u + 3u < weights_len) {
            float w0 = weights[v * 4u + 0u];
            float w1 = weights[v * 4u + 1u];
            float w2 = weights[v * 4u + 2u];
            float w3 = weights[v * 4u + 3u];
            float wsum = w0 + w1 + w2 + w3;
            if (wsum > 1e-6f) {
                float inv = 1.0f / wsum;
                w0 *= inv; w1 *= inv; w2 *= inv; w3 *= inv;
                memset(m, 0, sizeof(m));
                const float ws[4] = {w0, w1, w2, w3};
                const uint16_t js[4] = {
                    joints[v * 4u + 0u], joints[v * 4u + 1u],
                    joints[v * 4u + 2u], joints[v * 4u + 3u]
                };
                for (int k = 0; k < 4; k++) {
                    if (ws[k] <= 0.0f) continue;
                    size_t jidx = (size_t)sbase + (size_t)js[k];
                    if (jidx >= n_joints) continue;
                    const float *jm = joint_mats + jidx * 16u;
                    float wk = ws[k];
                    for (int c = 0; c < 16; c++) m[c] += wk * jm[c];
                }
            } else {
                memset(m, 0, sizeof(m));
                m[0] = m[5] = m[10] = m[15] = 1.0f;
            }
        } else {
            uint32_t nid = (v < vn_len) ? vert_node[v] : 0u;
            if (nid < n_nodes) {
                memcpy(m, node_mats + (size_t)nid * 16u, sizeof(m));
            } else {
                memset(m, 0, sizeof(m));
                m[0] = m[5] = m[10] = m[15] = 1.0f;
            }
        }

        out_pos[v * 3u + 0u] = m[0]*px + m[4]*py + m[8]*pz  + m[12];
        out_pos[v * 3u + 1u] = m[1]*px + m[5]*py + m[9]*pz  + m[13];
        out_pos[v * 3u + 2u] = m[2]*px + m[6]*py + m[10]*pz + m[14];

        float c00 = m[5]*m[10] - m[9]*m[6];
        float c01 = m[8]*m[6]  - m[4]*m[10];
        float c02 = m[4]*m[9]  - m[8]*m[5];
        float c10 = m[9]*m[2]  - m[1]*m[10];
        float c11 = m[0]*m[10] - m[8]*m[2];
        float c12 = m[8]*m[1]  - m[0]*m[9];
        float c20 = m[1]*m[6]  - m[5]*m[2];
        float c21 = m[4]*m[2]  - m[0]*m[6];
        float c22 = m[0]*m[5]  - m[4]*m[1];

        float onx = c00*nx + c10*ny + c20*nz;
        float ony = c01*nx + c11*ny + c21*nz;
        float onz = c02*nx + c12*ny + c22*nz;
        float nl = sqrtf(onx*onx + ony*ony + onz*onz);
        if (nl > 1e-7f) { onx /= nl; ony /= nl; onz /= nl; }
        else { onx = 0.0f; ony = 1.0f; onz = 0.0f; }
        out_norm[v * 3u + 0u] = onx;
        out_norm[v * 3u + 1u] = ony;
        out_norm[v * 3u + 2u] = onz;
    }
}
