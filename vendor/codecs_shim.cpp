// Static C ABI bridge for:
//  1. EXT_meshopt_compression (zeux/meshoptimizer)
//  2. KHR_texture_basisu / KTX2 (BinomialLLC/basis_universal: ETC1S + UASTC + Zstd)
//  3. EXT_texture_webp (webmproject/libwebp)

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "meshoptimizer.h"
#include "basisu_transcoder.h"
#include "webp/decode.h"

static int g_basisu_init_done = 0;

extern "C" {

// mode: 0 = ATTRIBUTES, 1 = TRIANGLES, 2 = INDICES
// filter: 0 = NONE, 1 = OCTAHEDRAL, 2 = QUATERNION, 3 = EXPONENTIAL
int32_t gv_meshopt_decode(
    int32_t mode,
    int32_t filter,
    uint64_t count,
    uint64_t stride,
    const uint8_t *src, size_t src_len,
    uint8_t *dst, size_t dst_len
) {
    if (!src || !dst || count == 0 || stride == 0) return 0;
    if (dst_len < (size_t)(count * stride)) return 0;

    int rc = -1;
    if (mode == 0) {
        rc = meshopt_decodeVertexBuffer(dst, (size_t)count, (size_t)stride, src, src_len);
    } else if (mode == 1) {
        rc = meshopt_decodeIndexBuffer(dst, (size_t)count, (size_t)stride, src, src_len);
    } else if (mode == 2) {
        rc = meshopt_decodeIndexSequence(dst, (size_t)count, (size_t)stride, src, src_len);
    }
    if (rc != 0) return 0;

    if (filter == 1) {
        meshopt_decodeFilterOct(dst, (size_t)count, (size_t)stride);
    } else if (filter == 2) {
        meshopt_decodeFilterQuat(dst, (size_t)count, (size_t)stride);
    } else if (filter == 3) {
        meshopt_decodeFilterExp(dst, (size_t)count, (size_t)stride);
    }
    return 1;
}

uint8_t *gv_ktx2_decode_rgba(const uint8_t *data, size_t len, uint32_t *out_w, uint32_t *out_h) {
    if (!data || len < 12) return nullptr;
    if (!g_basisu_init_done) {
        basist::basisu_transcoder_init(true);
        g_basisu_init_done = 1;
    }

    basist::ktx2_transcoder dec;
    if (!dec.init(data, (uint32_t)len)) return nullptr;
    if (!dec.start_transcoding()) return nullptr;

    uint32_t w = dec.get_width();
    uint32_t h = dec.get_height();
    if (w == 0 || h == 0 || w > 8192 || h > 8192) return nullptr;

    size_t pixels = (size_t)w * (size_t)h;
    uint8_t *rgba = (uint8_t *)malloc(pixels * 4u);
    if (!rgba) return nullptr;

    bool ok = dec.transcode_image_level(
        0, 0, 0,
        rgba, (uint32_t)pixels,
        basist::transcoder_texture_format::cTFRGBA32,
        0
    );
    if (!ok) {
        free(rgba);
        return nullptr;
    }
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return rgba;
}

uint8_t *gv_webp_decode_rgba(const uint8_t *data, size_t len, uint32_t *out_w, uint32_t *out_h) {
    if (!data || len < 12) return nullptr;
    int w = 0, h = 0;
    uint8_t *decoded = WebPDecodeRGBA(data, len, &w, &h);
    if (!decoded || w <= 0 || h <= 0 || w > 8192 || h > 8192) {
        if (decoded) WebPFree(decoded);
        return nullptr;
    }
    size_t bytes = (size_t)w * (size_t)h * 4u;
    uint8_t *rgba = (uint8_t *)malloc(bytes);
    if (!rgba) {
        WebPFree(decoded);
        return nullptr;
    }
    memcpy(rgba, decoded, bytes);
    WebPFree(decoded);
    if (out_w) *out_w = (uint32_t)w;
    if (out_h) *out_h = (uint32_t)h;
    return rgba;
}

} // extern "C"
