// Clean C ABI wrapper over Google Draco mesh decoder for Blood glb_viewer.
// Supports POSITION, NORMAL, TEXCOORD_0, JOINTS_0, and WEIGHTS_0 attributes.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <vector>

#include "draco/compression/decode.h"
#include "draco/compression/encode.h"
#include "draco/core/decoder_buffer.h"
#include "draco/core/encoder_buffer.h"
#include "draco/mesh/mesh.h"

static std::vector<float> g_pos;
static std::vector<float> g_norm;
static std::vector<float> g_uv;
static std::vector<uint16_t> g_joints;
static std::vector<float> g_weights;
static std::vector<uint32_t> g_idx;
static int32_t g_flags = 0;

extern "C" {

int32_t gv_draco_open(
    const uint8_t *data, size_t len,
    int32_t pos_uid, int32_t norm_uid, int32_t uv_uid,
    int32_t joints_uid, int32_t weights_uid,
    uint32_t *out_vcount, uint32_t *out_icount
) {
    g_pos.clear();
    g_norm.clear();
    g_uv.clear();
    g_joints.clear();
    g_weights.clear();
    g_idx.clear();
    g_flags = 0;
    if (out_vcount) *out_vcount = 0;
    if (out_icount) *out_icount = 0;
    if (!data || len == 0) return 0;

    draco::DecoderBuffer buf;
    buf.Init(reinterpret_cast<const char *>(data), len);

    auto type_status = draco::Decoder::GetEncodedGeometryType(&buf);
    if (!type_status.ok() || type_status.value() != draco::TRIANGULAR_MESH) {
        return 0;
    }

    draco::Decoder decoder;
    auto mesh_status = decoder.DecodeMeshFromBuffer(&buf);
    if (!mesh_status.ok() || !mesh_status.value()) {
        return 0;
    }
    const draco::Mesh &mesh = *mesh_status.value();

    const draco::PointAttribute *pos_attr = nullptr;
    if (pos_uid >= 0) pos_attr = mesh.GetAttributeByUniqueId(static_cast<uint32_t>(pos_uid));
    if (!pos_attr) pos_attr = mesh.GetNamedAttribute(draco::GeometryAttribute::POSITION);
    if (!pos_attr) return 0;

    const draco::PointAttribute *norm_attr = nullptr;
    if (norm_uid >= 0) norm_attr = mesh.GetAttributeByUniqueId(static_cast<uint32_t>(norm_uid));
    if (!norm_attr) norm_attr = mesh.GetNamedAttribute(draco::GeometryAttribute::NORMAL);

    const draco::PointAttribute *uv_attr = nullptr;
    if (uv_uid >= 0) uv_attr = mesh.GetAttributeByUniqueId(static_cast<uint32_t>(uv_uid));
    if (!uv_attr) uv_attr = mesh.GetNamedAttribute(draco::GeometryAttribute::TEX_COORD);

    const draco::PointAttribute *joints_attr = nullptr;
    if (joints_uid >= 0) joints_attr = mesh.GetAttributeByUniqueId(static_cast<uint32_t>(joints_uid));

    const draco::PointAttribute *weights_attr = nullptr;
    if (weights_uid >= 0) weights_attr = mesh.GetAttributeByUniqueId(static_cast<uint32_t>(weights_uid));

    uint32_t vcount = mesh.num_points();
    uint32_t fcount = mesh.num_faces();
    if (vcount == 0 || fcount == 0) return 0;

    g_pos.resize(static_cast<size_t>(vcount) * 3u, 0.0f);
    if (norm_attr) {
        g_norm.resize(static_cast<size_t>(vcount) * 3u, 0.0f);
        g_flags |= 1;
    }
    if (uv_attr) {
        g_uv.resize(static_cast<size_t>(vcount) * 2u, 0.0f);
        g_flags |= 2;
    }
    if (joints_attr && weights_attr) {
        g_joints.resize(static_cast<size_t>(vcount) * 4u, 0u);
        g_weights.resize(static_cast<size_t>(vcount) * 4u, 0.0f);
        g_flags |= 4;
    }

    for (draco::PointIndex pi(0); pi < vcount; ++pi) {
        uint32_t i = pi.value();
        float p[3] = {0.0f, 0.0f, 0.0f};
        pos_attr->ConvertValue<float, 3>(pos_attr->mapped_index(pi), p);
        g_pos[i * 3u + 0u] = p[0];
        g_pos[i * 3u + 1u] = p[1];
        g_pos[i * 3u + 2u] = p[2];

        if (norm_attr) {
            float n[3] = {0.0f, 1.0f, 0.0f};
            norm_attr->ConvertValue<float, 3>(norm_attr->mapped_index(pi), n);
            g_norm[i * 3u + 0u] = n[0];
            g_norm[i * 3u + 1u] = n[1];
            g_norm[i * 3u + 2u] = n[2];
        }
        if (uv_attr) {
            float t[2] = {0.0f, 0.0f};
            uv_attr->ConvertValue<float, 2>(uv_attr->mapped_index(pi), t);
            g_uv[i * 2u + 0u] = t[0];
            g_uv[i * 2u + 1u] = t[1];
        }
        if (joints_attr && weights_attr) {
            uint16_t j[4] = {0u, 0u, 0u, 0u};
            joints_attr->ConvertValue<uint16_t, 4>(joints_attr->mapped_index(pi), j);
            float w[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            weights_attr->ConvertValue<float, 4>(weights_attr->mapped_index(pi), w);
            // Handle quantized unsigned byte/short weights if values exceed 1.01
            float wsum = w[0] + w[1] + w[2] + w[3];
            if (wsum > 1.01f) {
                float inv = 1.0f / wsum;
                w[0] *= inv; w[1] *= inv; w[2] *= inv; w[3] *= inv;
            }
            g_joints[i * 4u + 0u] = j[0];
            g_joints[i * 4u + 1u] = j[1];
            g_joints[i * 4u + 2u] = j[2];
            g_joints[i * 4u + 3u] = j[3];
            g_weights[i * 4u + 0u] = w[0];
            g_weights[i * 4u + 1u] = w[1];
            g_weights[i * 4u + 2u] = w[2];
            g_weights[i * 4u + 3u] = w[3];
        }
    }

    g_idx.resize(static_cast<size_t>(fcount) * 3u, 0u);
    for (draco::FaceIndex fi(0); fi < fcount; ++fi) {
        const auto &face = mesh.face(fi);
        uint32_t base = fi.value() * 3u;
        g_idx[base + 0u] = face[0].value();
        g_idx[base + 1u] = face[1].value();
        g_idx[base + 2u] = face[2].value();
    }

    if (out_vcount) *out_vcount = vcount;
    if (out_icount) *out_icount = fcount * 3u;
    return 1;
}

int32_t gv_draco_read(
    float *pos, size_t pos_len,
    float *norm, size_t norm_len,
    float *uv, size_t uv_len,
    uint16_t *joints, size_t joints_len,
    float *weights, size_t weights_len,
    uint32_t *idx, size_t idx_len
) {
    if (pos && pos_len >= g_pos.size() && !g_pos.empty()) {
        memcpy(pos, g_pos.data(), g_pos.size() * sizeof(float));
    }
    if (norm && norm_len >= g_norm.size() && !g_norm.empty()) {
        memcpy(norm, g_norm.data(), g_norm.size() * sizeof(float));
    }
    if (uv && uv_len >= g_uv.size() && !g_uv.empty()) {
        memcpy(uv, g_uv.data(), g_uv.size() * sizeof(float));
    }
    if (joints && joints_len >= g_joints.size() && !g_joints.empty()) {
        memcpy(joints, g_joints.data(), g_joints.size() * sizeof(uint16_t));
    }
    if (weights && weights_len >= g_weights.size() && !g_weights.empty()) {
        memcpy(weights, g_weights.data(), g_weights.size() * sizeof(float));
    }
    if (idx && idx_len >= g_idx.size() && !g_idx.empty()) {
        memcpy(idx, g_idx.data(), g_idx.size() * sizeof(uint32_t));
    }
    int32_t f = g_flags;
    g_pos.clear(); g_pos.shrink_to_fit();
    g_norm.clear(); g_norm.shrink_to_fit();
    g_uv.clear(); g_uv.shrink_to_fit();
    g_joints.clear(); g_joints.shrink_to_fit();
    g_weights.clear(); g_weights.shrink_to_fit();
    g_idx.clear(); g_idx.shrink_to_fit();
    g_flags = 0;
    return f;
}

int32_t gv_draco_encode(
    const float *pos, uint32_t vcount,
    const float *norm,
    const float *uv,
    const uint16_t *joints,
    const float *weights,
    const uint32_t *indices, uint32_t icount,
    uint8_t **out_bytes, size_t *out_len,
    int32_t out_uids[5]
) {
    if (out_bytes) *out_bytes = nullptr;
    if (out_len) *out_len = 0;
    if (out_uids) { for (int k = 0; k < 5; k++) out_uids[k] = -1; }
    if (!pos || vcount == 0 || !indices || icount < 3) return 0;

    uint32_t fcount = icount / 3u;
    draco::Mesh mesh;
    mesh.set_num_points(vcount);
    mesh.SetNumFaces(fcount);

    auto add_attr = [&](draco::GeometryAttribute::Type type, int comps, draco::DataType dt,
                        bool normalized, const void *src, size_t comp_bytes) -> int32_t {
        draco::GeometryAttribute ga;
        ga.Init(type, nullptr, static_cast<int8_t>(comps), dt, normalized,
                static_cast<int64_t>(comps * comp_bytes), 0);
        int aid = mesh.AddAttribute(ga, true, vcount);
        draco::PointAttribute *pa = mesh.attribute(aid);
        const uint8_t *bytes = static_cast<const uint8_t *>(src);
        size_t stride = static_cast<size_t>(comps) * comp_bytes;
        for (uint32_t i = 0; i < vcount; i++) {
            pa->SetAttributeValue(draco::AttributeValueIndex(i), bytes + static_cast<size_t>(i) * stride);
        }
        return static_cast<int32_t>(pa->unique_id());
    };

    int32_t pos_uid = add_attr(draco::GeometryAttribute::POSITION, 3, draco::DT_FLOAT32, false, pos, sizeof(float));
    int32_t norm_uid = norm ? add_attr(draco::GeometryAttribute::NORMAL, 3, draco::DT_FLOAT32, false, norm, sizeof(float)) : -1;
    int32_t uv_uid = uv ? add_attr(draco::GeometryAttribute::TEX_COORD, 2, draco::DT_FLOAT32, false, uv, sizeof(float)) : -1;
    int32_t j_uid = (joints && weights) ? add_attr(draco::GeometryAttribute::GENERIC, 4, draco::DT_UINT16, false, joints, sizeof(uint16_t)) : -1;
    int32_t w_uid = (joints && weights) ? add_attr(draco::GeometryAttribute::GENERIC, 4, draco::DT_FLOAT32, false, weights, sizeof(float)) : -1;

    for (uint32_t f = 0; f < fcount; f++) {
        draco::Mesh::Face face;
        face[0] = draco::PointIndex(indices[f * 3u + 0u]);
        face[1] = draco::PointIndex(indices[f * 3u + 1u]);
        face[2] = draco::PointIndex(indices[f * 3u + 2u]);
        mesh.SetFace(draco::FaceIndex(f), face);
    }

    draco::Encoder encoder;
    encoder.SetSpeedOptions(5, 5);
    encoder.SetAttributeQuantization(draco::GeometryAttribute::POSITION, 14);
    if (norm) encoder.SetAttributeQuantization(draco::GeometryAttribute::NORMAL, 10);
    if (uv) encoder.SetAttributeQuantization(draco::GeometryAttribute::TEX_COORD, 12);
    encoder.SetEncodingMethod(draco::MESH_EDGEBREAKER_ENCODING);

    draco::EncoderBuffer ebuf;
    auto st = encoder.EncodeMeshToBuffer(mesh, &ebuf);
    if (!st.ok() || ebuf.size() == 0) return 0;

    uint8_t *copy = static_cast<uint8_t *>(malloc(ebuf.size()));
    if (!copy) return 0;
    memcpy(copy, ebuf.data(), ebuf.size());

    if (out_bytes) *out_bytes = copy;
    if (out_len) *out_len = ebuf.size();
    if (out_uids) {
        out_uids[0] = pos_uid;
        out_uids[1] = norm_uid;
        out_uids[2] = uv_uid;
        out_uids[3] = j_uid;
        out_uids[4] = w_uid;
    }
    return 1;
}

} // extern "C"
