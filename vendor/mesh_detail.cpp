// Non-destructive Mesh Detail / LOD Processor for Blood 3D Viewer & Converter:
//  1. Decimate / LOD Simplification via meshoptimizer (meshopt_simplifyWithAttributes + welding)
//     Preserves UVs, normals, material boundaries, and skeletal skinning weights/joints.
//  2. Curved Smooth Subdivision via PN-Triangles (4x and 9x tris) with spatial-welded normals,
//     optional 45-deg Auto-Crease preservation (sharp corners stay crisp, curved surfaces smooth),
//     UV interpolation, and top-4 skeletal skinning weight blending.

#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>

#include "meshoptimizer.h"

namespace {

struct ProcessedMesh {
    std::vector<float> rest_pos;
    std::vector<float> rest_norm;
    std::vector<float> uvs;
    std::vector<uint32_t> indices;
    std::vector<uint32_t> tri_mats;
    std::vector<uint16_t> joints;
    std::vector<float> weights;
    std::vector<uint32_t> vert_node;
    std::vector<int32_t> vert_skin_base;
    bool has_jw = false;
    bool has_vn = false;

    void clear() {
        rest_pos.clear(); rest_pos.shrink_to_fit();
        rest_norm.clear(); rest_norm.shrink_to_fit();
        uvs.clear(); uvs.shrink_to_fit();
        indices.clear(); indices.shrink_to_fit();
        tri_mats.clear(); tri_mats.shrink_to_fit();
        joints.clear(); joints.shrink_to_fit();
        weights.clear(); weights.shrink_to_fit();
        vert_node.clear(); vert_node.shrink_to_fit();
        vert_skin_base.clear(); vert_skin_base.shrink_to_fit();
        has_jw = false;
        has_vn = false;
    }
};

static ProcessedMesh g_proc;
static std::string g_proc_err;

struct FullVert {
    float p[3];
    float n[3];
    float uv[2];
    uint16_t j[4];
    float w[4];
};

struct PosKey {
    int64_t x, y, z;
    bool operator==(const PosKey &o) const { return x == o.x && y == o.y && z == o.z; }
};

struct PosKeyHash {
    size_t operator()(const PosKey &k) const {
        uint64_t h = (uint64_t)k.x * 73856093ull ^ (uint64_t)k.y * 19349663ull ^ (uint64_t)k.z * 83492791ull;
        return (size_t)(h ^ (h >> 32));
    }
};

static inline PosKey quantize_pos(float x, float y, float z, float inv_eps) {
    return {
        (int64_t)llround((double)x * (double)inv_eps),
        (int64_t)llround((double)y * (double)inv_eps),
        (int64_t)llround((double)z * (double)inv_eps)
    };
}

// Blend skin weights from 3 vertices with barycentric weights (bw0, bw1, bw2), keeping top 4 normalized.
static void blend_skin_3(
    const uint16_t *joints, const float *weights,
    uint32_t v0, uint32_t v1, uint32_t v2,
    float b0, float b1, float b2,
    uint16_t out_j[4], float out_w[4]
) {
    uint16_t cand_j[12];
    float cand_w[12];
    int cnt = 0;

    auto add_jw = [&](uint16_t j, float w) {
        if (w <= 1e-6f) return;
        for (int i = 0; i < cnt; i++) {
            if (cand_j[i] == j) { cand_w[i] += w; return; }
        }
        if (cnt < 12) { cand_j[cnt] = j; cand_w[cnt] = w; cnt++; }
    };

    const uint32_t vs[3] = {v0, v1, v2};
    const float bs[3] = {b0, b1, b2};
    for (int t = 0; t < 3; t++) {
        if (bs[t] <= 1e-6f) continue;
        size_t base = (size_t)vs[t] * 4u;
        for (int k = 0; k < 4; k++) {
            add_jw(joints[base + k], weights[base + k] * bs[t]);
        }
    }

    // Pick top 4
    for (int s = 0; s < 4; s++) { out_j[s] = 0; out_w[s] = 0.0f; }
    for (int i = 0; i < cnt; i++) {
        for (int s = 0; s < 4; s++) {
            if (cand_w[i] > out_w[s]) {
                for (int d = 3; d > s; d--) { out_j[d] = out_j[d - 1]; out_w[d] = out_w[d - 1]; }
                out_j[s] = cand_j[i];
                out_w[s] = cand_w[i];
                break;
            }
        }
    }
    float sum = out_w[0] + out_w[1] + out_w[2] + out_w[3];
    if (sum > 1e-6f) {
        float inv = 1.0f / sum;
        for (int s = 0; s < 4; s++) out_w[s] *= inv;
    } else {
        out_w[0] = 1.0f;
    }
}

// ============================================================================
// 1. LOD Simplification (meshoptimizer)
// ============================================================================

struct SimplifyGroup {
    uint32_t owner_node;
    int32_t skin_base;
    uint32_t mat_id;
    std::vector<FullVert> raw_verts;
};

static int32_t run_simplify(
    float target_ratio,
    const float *rest_pos, size_t vc,
    const float *rest_norm, bool has_norm,
    const float *uv, bool has_uv,
    const uint32_t *idx, size_t tc,
    const uint32_t *tri_mats, size_t tm_len,
    const uint16_t *joints, const float *weights, bool has_jw,
    const uint32_t *vert_node, const int32_t *vert_skin_base, bool has_vn
) {
    if (target_ratio < 0.02f) target_ratio = 0.02f;
    if (target_ratio > 0.99f) target_ratio = 0.99f;

    std::vector<SimplifyGroup> groups;
    std::unordered_map<uint64_t, size_t> gmap;

    for (size_t t = 0; t < tc; t++) {
        uint32_t i0 = idx[t * 3 + 0], i1 = idx[t * 3 + 1], i2 = idx[t * 3 + 2];
        if (i0 >= vc || i1 >= vc || i2 >= vc) continue;
        uint32_t mat_id = (t < tm_len) ? tri_mats[t] : 0u;
        uint32_t onode = has_vn ? vert_node[i0] : 0u;
        int32_t sbase = has_vn ? vert_skin_base[i0] : -1;

        uint64_t key = ((uint64_t)onode << 40) ^ ((uint64_t)(uint32_t)(sbase + 1) << 20) ^ (uint64_t)mat_id;
        auto it = gmap.find(key);
        size_t gi = 0;
        if (it == gmap.end()) {
            gi = groups.size();
            gmap[key] = gi;
            SimplifyGroup sg;
            sg.owner_node = onode;
            sg.skin_base = sbase;
            sg.mat_id = mat_id;
            groups.push_back(std::move(sg));
        } else {
            gi = it->second;
        }

        SimplifyGroup &sg = groups[gi];
        uint32_t tv[3] = {i0, i1, i2};
        for (int k = 0; k < 3; k++) {
            uint32_t v = tv[k];
            FullVert fv;
            memset(&fv, 0, sizeof(fv));
            fv.p[0] = rest_pos[v * 3 + 0];
            fv.p[1] = rest_pos[v * 3 + 1];
            fv.p[2] = rest_pos[v * 3 + 2];
            if (has_norm) {
                fv.n[0] = rest_norm[v * 3 + 0];
                fv.n[1] = rest_norm[v * 3 + 1];
                fv.n[2] = rest_norm[v * 3 + 2];
            } else {
                fv.n[1] = 1.0f;
            }
            if (has_uv) {
                fv.uv[0] = uv[v * 2 + 0];
                fv.uv[1] = uv[v * 2 + 1];
            }
            if (has_jw) {
                for (int s = 0; s < 4; s++) {
                    fv.j[s] = joints[v * 4 + s];
                    fv.w[s] = weights[v * 4 + s];
                }
            }
            sg.raw_verts.push_back(fv);
        }
    }

    g_proc.has_jw = has_jw;
    g_proc.has_vn = has_vn;

    const float attr_weights[5] = {0.5f, 0.5f, 0.5f, 0.35f, 0.35f};

    for (const SimplifyGroup &sg : groups) {
        size_t ic = sg.raw_verts.size();
        if (ic < 3) continue;

        // 1. Weld exact duplicate corner vertices (critical for FBX/OBJ/STL triangle soups!)
        std::vector<unsigned int> remap(ic);
        size_t uvc = meshopt_generateVertexRemap(remap.data(), nullptr, ic, sg.raw_verts.data(), ic, sizeof(FullVert));
        std::vector<FullVert> uverts(uvc);
        std::vector<unsigned int> uidx(ic);
        meshopt_remapVertexBuffer(uverts.data(), sg.raw_verts.data(), ic, sizeof(FullVert), remap.data());
        meshopt_remapIndexBuffer(uidx.data(), nullptr, ic, remap.data());

        // 2. Pack attributes (nx, ny, nz, u, v) for attribute-preserving simplification
        std::vector<float> attrs(uvc * 5u);
        for (size_t i = 0; i < uvc; i++) {
            attrs[i * 5 + 0] = uverts[i].n[0];
            attrs[i * 5 + 1] = uverts[i].n[1];
            attrs[i * 5 + 2] = uverts[i].n[2];
            attrs[i * 5 + 3] = uverts[i].uv[0];
            attrs[i * 5 + 4] = uverts[i].uv[1];
        }

        size_t in_tris = ic / 3u;
        size_t target_tris = (size_t)llround((double)in_tris * (double)target_ratio);
        if (target_tris < 1u) target_tris = 1u;
        size_t target_ic = target_tris * 3u;

        std::vector<unsigned int> simp_idx(ic);
        float target_err = (target_ratio <= 0.15f) ? 0.25f : ((target_ratio <= 0.30f) ? 0.12f : 0.05f);
        unsigned int opts = meshopt_SimplifyErrorClamped;
        if (target_ratio <= 0.30f) opts |= meshopt_SimplifyPermissive;

        float res_err = 0.0f;
        size_t out_ic = meshopt_simplifyWithAttributes(
            simp_idx.data(), uidx.data(), ic,
            &uverts[0].p[0], uvc, sizeof(FullVert),
            attrs.data(), 5u * sizeof(float),
            attr_weights, 5u,
            nullptr,
            target_ic, target_err, opts, &res_err
        );

        // If topology/seam constraints prevented reaching aggressive targets, retry with permissive + higher error
        if (out_ic > target_ic + (target_ic / 3u) && in_tris >= 8u) {
            out_ic = meshopt_simplifyWithAttributes(
                simp_idx.data(), uidx.data(), ic,
                &uverts[0].p[0], uvc, sizeof(FullVert),
                attrs.data(), 5u * sizeof(float),
                attr_weights, 5u,
                nullptr,
                target_ic, 0.5f, meshopt_SimplifyPermissive | meshopt_SimplifyPrune | meshopt_SimplifyErrorClamped, &res_err
            );
        }
        // Final sloppy fallback for extreme reductions (e.g., 10% on dense disconnected meshes)
        if (out_ic > target_ic * 2u && target_ratio <= 0.30f && in_tris >= 12u) {
            size_t sloppy_ic = meshopt_simplifySloppy(
                simp_idx.data(), uidx.data(), ic,
                &uverts[0].p[0], uvc, sizeof(FullVert),
                nullptr, target_ic, 0.6f, &res_err
            );
            if (sloppy_ic >= 3u) out_ic = sloppy_ic;
        }

        if (out_ic < 3u) {
            // Keep original small piece rather than vanishing completely
            simp_idx = uidx;
            out_ic = ic;
        }
        simp_idx.resize(out_ic);

        // 3. Compact surviving vertices for this group
        std::vector<unsigned int> compact_remap(uvc);
        size_t compact_vc = meshopt_optimizeVertexFetchRemap(compact_remap.data(), simp_idx.data(), out_ic, uvc);
        std::vector<FullVert> cverts(compact_vc);
        meshopt_remapVertexBuffer(cverts.data(), uverts.data(), uvc, sizeof(FullVert), compact_remap.data());
        meshopt_remapIndexBuffer(simp_idx.data(), simp_idx.data(), out_ic, compact_remap.data());

        uint32_t base_v = (uint32_t)(g_proc.rest_pos.size() / 3u);
        for (size_t i = 0; i < compact_vc; i++) {
            const FullVert &fv = cverts[i];
            g_proc.rest_pos.push_back(fv.p[0]);
            g_proc.rest_pos.push_back(fv.p[1]);
            g_proc.rest_pos.push_back(fv.p[2]);
            g_proc.rest_norm.push_back(fv.n[0]);
            g_proc.rest_norm.push_back(fv.n[1]);
            g_proc.rest_norm.push_back(fv.n[2]);
            g_proc.uvs.push_back(fv.uv[0]);
            g_proc.uvs.push_back(fv.uv[1]);
            if (has_jw) {
                for (int s = 0; s < 4; s++) {
                    g_proc.joints.push_back(fv.j[s]);
                    g_proc.weights.push_back(fv.w[s]);
                }
            }
            if (has_vn) {
                g_proc.vert_node.push_back(sg.owner_node);
                g_proc.vert_skin_base.push_back(sg.skin_base);
            }
        }
        for (size_t k = 0; k < out_ic; k++) {
            g_proc.indices.push_back(base_v + simp_idx[k]);
        }
        size_t out_tris = out_ic / 3u;
        for (size_t t = 0; t < out_tris; t++) {
            g_proc.tri_mats.push_back(sg.mat_id);
        }
    }

    if (g_proc.indices.size() < 3u) {
        g_proc_err = "Simplification produced empty mesh";
        g_proc.clear();
        return 0;
    }
    return 1;
}

// ============================================================================
// 2. Curved Smooth Subdivision (PN-Triangles + Welded Auto-Crease Normals)
// ============================================================================

static int32_t run_smooth_subdivide(
    int level,
    int32_t preserve_creases,
    const float *rest_pos, size_t vc,
    const float *rest_norm, bool has_norm,
    const float *uv, bool has_uv,
    const uint32_t *idx, size_t tc,
    const uint32_t *tri_mats, size_t tm_len,
    const uint16_t *joints, const float *weights, bool has_jw,
    const uint32_t *vert_node, const int32_t *vert_skin_base, bool has_vn
) {
    if (level < 2) level = 2;
    if (level > 3) level = 3;

    const uint64_t MAX_TRIS = 650000ull;
    uint64_t est_tris = (uint64_t)tc * (uint64_t)(level * level);
    if (est_tris > MAX_TRIS) {
        g_proc_err = "Subdivide menghasilkan " + std::to_string(est_tris) +
                     " tris (batas aman 650,000 tris). Gunakan level lebih kecil atau kurangi tris dulu.";
        return 0;
    }

    // 1. Compute bounding box diagonal for position welding epsilon
    float mn[3] = {rest_pos[0], rest_pos[1], rest_pos[2]};
    float mx[3] = {rest_pos[0], rest_pos[1], rest_pos[2]};
    for (size_t i = 1; i < vc; i++) {
        for (int c = 0; c < 3; c++) {
            float v = rest_pos[i * 3 + c];
            if (v < mn[c]) mn[c] = v;
            if (v > mx[c]) mx[c] = v;
        }
    }
    float diag = sqrtf((mx[0]-mn[0])*(mx[0]-mn[0]) + (mx[1]-mn[1])*(mx[1]-mn[1]) + (mx[2]-mn[2])*(mx[2]-mn[2]));
    float eps = std::max(diag * 1e-4f, 1e-6f);
    float inv_eps = 1.0f / eps;

    // 2. Compute per-triangle face normals (both area-weighted and unit) & build spatial adjacency
    std::vector<float> face_wn(tc * 3u, 0.0f);
    std::vector<float> face_un(tc * 3u, 0.0f);
    std::unordered_map<PosKey, std::vector<uint32_t>, PosKeyHash> pos_tris;
    pos_tris.reserve(vc);

    for (size_t t = 0; t < tc; t++) {
        uint32_t i0 = idx[t * 3 + 0], i1 = idx[t * 3 + 1], i2 = idx[t * 3 + 2];
        if (i0 >= vc || i1 >= vc || i2 >= vc) continue;
        float e1x = rest_pos[i1*3+0] - rest_pos[i0*3+0];
        float e1y = rest_pos[i1*3+1] - rest_pos[i0*3+1];
        float e1z = rest_pos[i1*3+2] - rest_pos[i0*3+2];
        float e2x = rest_pos[i2*3+0] - rest_pos[i0*3+0];
        float e2y = rest_pos[i2*3+1] - rest_pos[i0*3+1];
        float e2z = rest_pos[i2*3+2] - rest_pos[i0*3+2];
        float nx = e1y*e2z - e1z*e2y;
        float ny = e1z*e2x - e1x*e2z;
        float nz = e1x*e2y - e1y*e2x;
        face_wn[t*3+0] = nx; face_wn[t*3+1] = ny; face_wn[t*3+2] = nz;
        float l = sqrtf(nx*nx + ny*ny + nz*nz);
        if (l > 1e-12f) {
            face_un[t*3+0] = nx / l; face_un[t*3+1] = ny / l; face_un[t*3+2] = nz / l;
        } else {
            face_un[t*3+1] = 1.0f;
        }
        pos_tris[quantize_pos(rest_pos[i0*3+0], rest_pos[i0*3+1], rest_pos[i0*3+2], inv_eps)].push_back((uint32_t)t);
        pos_tris[quantize_pos(rest_pos[i1*3+0], rest_pos[i1*3+1], rest_pos[i1*3+2], inv_eps)].push_back((uint32_t)t);
        pos_tris[quantize_pos(rest_pos[i2*3+0], rest_pos[i2*3+1], rest_pos[i2*3+2], inv_eps)].push_back((uint32_t)t);
    }

    auto corner_smooth_normal = [&](size_t t, uint32_t vi, float out_n[3]) {
        PosKey k = quantize_pos(rest_pos[vi*3+0], rest_pos[vi*3+1], rest_pos[vi*3+2], inv_eps);
        auto it = pos_tris.find(k);
        float sx = 0.0f, sy = 0.0f, sz = 0.0f;
        float fnx = face_un[t*3+0], fny = face_un[t*3+1], fnz = face_un[t*3+2];
        if (it != pos_tris.end()) {
            for (uint32_t ot : it->second) {
                if (preserve_creases) {
                    float d = face_un[ot*3+0]*fnx + face_un[ot*3+1]*fny + face_un[ot*3+2]*fnz;
                    if (d < 0.7071f) continue; // Preserve sharp edges > 45 deg
                }
                sx += face_wn[ot*3+0];
                sy += face_wn[ot*3+1];
                sz += face_wn[ot*3+2];
            }
        }
        float l = sqrtf(sx*sx + sy*sy + sz*sz);
        if (l > 1e-12f) {
            out_n[0] = sx / l; out_n[1] = sy / l; out_n[2] = sz / l;
        } else if (has_norm) {
            out_n[0] = rest_norm[vi*3+0]; out_n[1] = rest_norm[vi*3+1]; out_n[2] = rest_norm[vi*3+2];
        } else {
            out_n[0] = fnx; out_n[1] = fny; out_n[2] = fnz;
        }
    };

    // 3. Evaluate Curved PN-Triangle Bézier surface per triangle and collect per group
    std::vector<SimplifyGroup> groups;
    std::unordered_map<uint64_t, size_t> gmap;

    // Precompute barycentric grid indices for level n (n=2 -> 6 pts/4 tris, n=3 -> 10 pts/9 tris)
    struct BaryPt { float w, u, v; };
    std::vector<BaryPt> grid_pts;
    std::vector<int> row_start(level + 1);
    for (int r = 0; r <= level; r++) {
        row_start[r] = (int)grid_pts.size();
        for (int c = 0; c <= level - r; c++) {
            float v_b = (float)r / (float)level;
            float u_b = (float)c / (float)level;
            float w_b = 1.0f - u_b - v_b;
            grid_pts.push_back({w_b, u_b, v_b});
        }
    }
    struct SubTri { int a, b, c; };
    std::vector<SubTri> sub_tris;
    for (int r = 0; r < level; r++) {
        int cols = level - r;
        for (int c = 0; c < cols; c++) {
            int p00 = row_start[r] + c;
            int p10 = row_start[r] + c + 1;
            int p01 = row_start[r + 1] + c;
            sub_tris.push_back({p00, p10, p01});
            if (c + 1 < cols) {
                int p11 = row_start[r + 1] + c + 1;
                sub_tris.push_back({p10, p11, p01});
            }
        }
    }

    const int n_gpts = (int)grid_pts.size();
    std::vector<FullVert> local_pts((size_t)n_gpts);

    for (size_t t = 0; t < tc; t++) {
        uint32_t i0 = idx[t * 3 + 0], i1 = idx[t * 3 + 1], i2 = idx[t * 3 + 2];
        if (i0 >= vc || i1 >= vc || i2 >= vc) continue;

        uint32_t mat_id = (t < tm_len) ? tri_mats[t] : 0u;
        uint32_t onode = has_vn ? vert_node[i0] : 0u;
        int32_t sbase = has_vn ? vert_skin_base[i0] : -1;

        uint64_t key = ((uint64_t)onode << 40) ^ ((uint64_t)(uint32_t)(sbase + 1) << 20) ^ (uint64_t)mat_id;
        auto it = gmap.find(key);
        size_t gi = 0;
        if (it == gmap.end()) {
            gi = groups.size();
            gmap[key] = gi;
            SimplifyGroup sg;
            sg.owner_node = onode; sg.skin_base = sbase; sg.mat_id = mat_id;
            groups.push_back(std::move(sg));
        } else {
            gi = it->second;
        }
        SimplifyGroup &sg = groups[gi];

        const float P0[3] = {rest_pos[i0*3+0], rest_pos[i0*3+1], rest_pos[i0*3+2]};
        const float P1[3] = {rest_pos[i1*3+0], rest_pos[i1*3+1], rest_pos[i1*3+2]};
        const float P2[3] = {rest_pos[i2*3+0], rest_pos[i2*3+1], rest_pos[i2*3+2]};
        float N0[3], N1[3], N2[3];
        corner_smooth_normal(t, i0, N0);
        corner_smooth_normal(t, i1, N1);
        corner_smooth_normal(t, i2, N2);

        // PN-Triangle cubic Bézier control points (Vlachos et al. 2001)
        auto edge_cp = [](const float pa[3], const float pb[3], const float na[3], float out[3]) {
            float d = (pb[0]-pa[0])*na[0] + (pb[1]-pa[1])*na[1] + (pb[2]-pa[2])*na[2];
            out[0] = (2.0f * pa[0] + pb[0] - d * na[0]) / 3.0f;
            out[1] = (2.0f * pa[1] + pb[1] - d * na[1]) / 3.0f;
            out[2] = (2.0f * pa[2] + pb[2] - d * na[2]) / 3.0f;
        };
        float b210[3], b120[3], b021[3], b012[3], b102[3], b201[3], b111[3];
        edge_cp(P0, P1, N0, b210);
        edge_cp(P1, P0, N1, b120);
        edge_cp(P1, P2, N1, b021);
        edge_cp(P2, P1, N2, b012);
        edge_cp(P2, P0, N2, b102);
        edge_cp(P0, P2, N0, b201);
        for (int c = 0; c < 3; c++) {
            float E = (b210[c] + b120[c] + b021[c] + b012[c] + b102[c] + b201[c]) / 6.0f;
            float V = (P0[c] + P1[c] + P2[c]) / 3.0f;
            b111[c] = E + (E - V) * 0.5f;
        }

        // Quadratic PN-Triangle normal control points for smooth curved shading
        auto edge_ncp = [](const float pa[3], const float pb[3], const float na[3], const float nb[3], float out[3]) {
            float dp[3] = {pb[0]-pa[0], pb[1]-pa[1], pb[2]-pa[2]};
            float dp2 = dp[0]*dp[0] + dp[1]*dp[1] + dp[2]*dp[2];
            float v = (dp2 > 1e-12f) ? (2.0f * (dp[0]*(na[0]+nb[0]) + dp[1]*(na[1]+nb[1]) + dp[2]*(na[2]+nb[2])) / dp2) : 0.0f;
            out[0] = na[0] + nb[0] - v * dp[0];
            out[1] = na[1] + nb[1] - v * dp[1];
            out[2] = na[2] + nb[2] - v * dp[2];
            float l = sqrtf(out[0]*out[0] + out[1]*out[1] + out[2]*out[2]);
            if (l > 1e-7f) { out[0] /= l; out[1] /= l; out[2] /= l; }
            else { out[0] = na[0]; out[1] = na[1]; out[2] = na[2]; }
        };
        float n110[3], n011[3], n101[3];
        edge_ncp(P0, P1, N0, N1, n110);
        edge_ncp(P1, P2, N1, N2, n011);
        edge_ncp(P2, P0, N2, N0, n101);

        for (int p = 0; p < n_gpts; p++) {
            float w = grid_pts[p].w, u = grid_pts[p].u, v = grid_pts[p].v;
            float w2 = w*w, u2 = u*u, v2 = v*v;
            float w3 = w2*w, u3 = u2*u, v3 = v2*v;

            FullVert fv;
            memset(&fv, 0, sizeof(fv));
            for (int c = 0; c < 3; c++) {
                fv.p[c] = P0[c]*w3 + P1[c]*u3 + P2[c]*v3
                        + 3.0f*b210[c]*w2*u + 3.0f*b120[c]*w*u2
                        + 3.0f*b201[c]*w2*v + 3.0f*b021[c]*u2*v
                        + 3.0f*b102[c]*w*v2 + 3.0f*b012[c]*u*v2
                        + 6.0f*b111[c]*w*u*v;
                fv.n[c] = N0[c]*w2 + N1[c]*u2 + N2[c]*v2
                        + n110[c]*w*u + n011[c]*u*v + n101[c]*w*v;
            }
            float nl = sqrtf(fv.n[0]*fv.n[0] + fv.n[1]*fv.n[1] + fv.n[2]*fv.n[2]);
            if (nl > 1e-7f) { fv.n[0] /= nl; fv.n[1] /= nl; fv.n[2] /= nl; }
            else { fv.n[0] = N0[0]; fv.n[1] = N0[1]; fv.n[2] = N0[2]; }

            if (has_uv) {
                fv.uv[0] = uv[i0*2+0]*w + uv[i1*2+0]*u + uv[i2*2+0]*v;
                fv.uv[1] = uv[i0*2+1]*w + uv[i1*2+1]*u + uv[i2*2+1]*v;
            }
            if (has_jw) {
                blend_skin_3(joints, weights, i0, i1, i2, w, u, v, fv.j, fv.w);
            }
            local_pts[p] = fv;
        }

        for (const SubTri &st : sub_tris) {
            sg.raw_verts.push_back(local_pts[st.a]);
            sg.raw_verts.push_back(local_pts[st.b]);
            sg.raw_verts.push_back(local_pts[st.c]);
        }
    }

    // 4. Weld shared vertices per group for compact memory & fast skinning/rendering
    g_proc.has_jw = has_jw;
    g_proc.has_vn = has_vn;
    for (const SimplifyGroup &sg : groups) {
        size_t ic = sg.raw_verts.size();
        if (ic < 3) continue;
        std::vector<unsigned int> remap(ic);
        size_t uvc = meshopt_generateVertexRemap(remap.data(), nullptr, ic, sg.raw_verts.data(), ic, sizeof(FullVert));
        std::vector<FullVert> uverts(uvc);
        std::vector<unsigned int> uidx(ic);
        meshopt_remapVertexBuffer(uverts.data(), sg.raw_verts.data(), ic, sizeof(FullVert), remap.data());
        meshopt_remapIndexBuffer(uidx.data(), nullptr, ic, remap.data());

        uint32_t base_v = (uint32_t)(g_proc.rest_pos.size() / 3u);
        for (size_t i = 0; i < uvc; i++) {
            const FullVert &fv = uverts[i];
            g_proc.rest_pos.push_back(fv.p[0]);
            g_proc.rest_pos.push_back(fv.p[1]);
            g_proc.rest_pos.push_back(fv.p[2]);
            g_proc.rest_norm.push_back(fv.n[0]);
            g_proc.rest_norm.push_back(fv.n[1]);
            g_proc.rest_norm.push_back(fv.n[2]);
            g_proc.uvs.push_back(fv.uv[0]);
            g_proc.uvs.push_back(fv.uv[1]);
            if (has_jw) {
                for (int s = 0; s < 4; s++) {
                    g_proc.joints.push_back(fv.j[s]);
                    g_proc.weights.push_back(fv.w[s]);
                }
            }
            if (has_vn) {
                g_proc.vert_node.push_back(sg.owner_node);
                g_proc.vert_skin_base.push_back(sg.skin_base);
            }
        }
        for (size_t k = 0; k < ic; k++) {
            g_proc.indices.push_back(base_v + uidx[k]);
        }
        size_t out_tris = ic / 3u;
        for (size_t t = 0; t < out_tris; t++) {
            g_proc.tri_mats.push_back(sg.mat_id);
        }
    }

    if (g_proc.indices.size() < 3u) {
        g_proc_err = "Subdivision produced empty mesh";
        g_proc.clear();
        return 0;
    }
    return 1;
}

} // anonymous namespace

extern "C" {

int32_t gv_mesh_detail_last_error(uint8_t *out, size_t cap) {
    if (!out || cap == 0 || g_proc_err.empty()) return 0;
    size_t n = std::min(cap, g_proc_err.size());
    memcpy(out, g_proc_err.data(), n);
    return (int32_t)n;
}

int32_t gv_mesh_process(
    int32_t mode,
    float param,
    int32_t preserve_creases,
    const float *rest_pos, size_t rp_len,
    const float *rest_norm, size_t rn_len,
    const float *uv, size_t uv_len,
    const uint32_t *idx, size_t idx_len,
    const uint32_t *tri_mats, size_t tm_len,
    const uint16_t *joints, size_t j_len,
    const float *weights, size_t w_len,
    const uint32_t *vert_node, size_t vn_len,
    const int32_t *vert_skin_base, size_t vs_len,
    uint32_t *out_counts, size_t oc_len
) {
    g_proc.clear();
    g_proc_err.clear();
    if (!rest_pos || rp_len < 9 || !idx || idx_len < 3 || !out_counts || oc_len < 5) {
        g_proc_err = "Invalid mesh input";
        return 0;
    }

    size_t vc = rp_len / 3u;
    size_t tc = idx_len / 3u;
    bool has_norm = (rest_norm != nullptr && rn_len >= vc * 3u);
    bool has_uv = (uv != nullptr && uv_len >= vc * 2u);
    bool has_jw = (joints != nullptr && weights != nullptr && j_len >= vc * 4u && w_len >= vc * 4u);
    bool has_vn = (vert_node != nullptr && vert_skin_base != nullptr && vn_len >= vc && vs_len >= vc);

    int32_t ok = 0;
    if (mode == 1) {
        ok = run_simplify(
            param, rest_pos, vc, rest_norm, has_norm, uv, has_uv,
            idx, tc, tri_mats, tm_len, joints, weights, has_jw,
            vert_node, vert_skin_base, has_vn
        );
    } else if (mode == 2) {
        int lvl = (int)llround((double)param);
        ok = run_smooth_subdivide(
            lvl, preserve_creases, rest_pos, vc, rest_norm, has_norm, uv, has_uv,
            idx, tc, tri_mats, tm_len, joints, weights, has_jw,
            vert_node, vert_skin_base, has_vn
        );
    } else {
        g_proc_err = "Unknown mesh detail mode";
        return 0;
    }

    if (!ok) return 0;

    out_counts[0] = (uint32_t)(g_proc.rest_pos.size() / 3u);
    out_counts[1] = (uint32_t)g_proc.indices.size();
    out_counts[2] = (uint32_t)g_proc.tri_mats.size();
    out_counts[3] = g_proc.has_jw ? 1u : 0u;
    out_counts[4] = g_proc.has_vn ? 1u : 0u;
    return 1;
}

void gv_mesh_process_read(
    float *pos, size_t pos_len,
    float *norm, size_t norm_len,
    float *uv, size_t uv_len,
    uint32_t *idx, size_t idx_len,
    uint32_t *tri_mats, size_t tm_len,
    uint16_t *joints, size_t j_len,
    float *weights, size_t w_len,
    uint32_t *vert_node, size_t vn_len,
    int32_t *vert_skin_base, size_t vs_len
) {
    if (pos && pos_len >= g_proc.rest_pos.size() && !g_proc.rest_pos.empty())
        memcpy(pos, g_proc.rest_pos.data(), g_proc.rest_pos.size() * sizeof(float));
    if (norm && norm_len >= g_proc.rest_norm.size() && !g_proc.rest_norm.empty())
        memcpy(norm, g_proc.rest_norm.data(), g_proc.rest_norm.size() * sizeof(float));
    if (uv && uv_len >= g_proc.uvs.size() && !g_proc.uvs.empty())
        memcpy(uv, g_proc.uvs.data(), g_proc.uvs.size() * sizeof(float));
    if (idx && idx_len >= g_proc.indices.size() && !g_proc.indices.empty())
        memcpy(idx, g_proc.indices.data(), g_proc.indices.size() * sizeof(uint32_t));
    if (tri_mats && tm_len >= g_proc.tri_mats.size() && !g_proc.tri_mats.empty())
        memcpy(tri_mats, g_proc.tri_mats.data(), g_proc.tri_mats.size() * sizeof(uint32_t));
    if (joints && j_len >= g_proc.joints.size() && !g_proc.joints.empty())
        memcpy(joints, g_proc.joints.data(), g_proc.joints.size() * sizeof(uint16_t));
    if (weights && w_len >= g_proc.weights.size() && !g_proc.weights.empty())
        memcpy(weights, g_proc.weights.data(), g_proc.weights.size() * sizeof(float));
    if (vert_node && vn_len >= g_proc.vert_node.size() && !g_proc.vert_node.empty())
        memcpy(vert_node, g_proc.vert_node.data(), g_proc.vert_node.size() * sizeof(uint32_t));
    if (vert_skin_base && vs_len >= g_proc.vert_skin_base.size() && !g_proc.vert_skin_base.empty())
        memcpy(vert_skin_base, g_proc.vert_skin_base.data(), g_proc.vert_skin_base.size() * sizeof(int32_t));
    g_proc.clear();
}

} // extern "C"
