// Universal 3D Model Exporter for PolyCraft 3D:
//  - glTF 2.0 Binary (.glb): PBR materials, embedded PNG textures, skeletal skinning,
//    multi-clip animations (both glTF/GLB and live FBX scenes via ufbx), optional KHR_draco_mesh_compression
//  - glTF 2.0 JSON (.gltf): self-contained data URI buffer & PNG textures, skinning & animation
//  - Wavefront OBJ (.obj + .mtl + .png textures)
//  - STL Binary (.stl)
//  - Stanford PLY Binary Little-Endian (.ply)
//  - Transform pipeline: uniform scale multiplier + automatic Ground & Center (X/Z=0, minY=0)

#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <sstream>
#include <iomanip>

#include "ufbx.h"

extern "C" {
    int32_t gv_tex_count(void);
    int32_t gv_tex_encode_png(int32_t slot, uint8_t **out_buf, size_t *out_len);
    int32_t gv_draco_encode(
        const float *pos, uint32_t vcount,
        const float *norm,
        const float *uv,
        const uint16_t *joints,
        const float *weights,
        const uint32_t *indices, uint32_t icount,
        uint8_t **out_bytes, size_t *out_len,
        int32_t out_uids[5]
    );
    const ufbx_scene *gv_extra_get_fbx_scene(void);
    size_t gv_extra_get_fbx_skin_count(void);
    int32_t gv_extra_get_fbx_skin_info(size_t idx, uint32_t *mesh_idx, uint32_t *def_idx, int32_t *joint_base, uint32_t *joint_count);
}

// ============================================================================
// Utilities (UTF-8 Windows file IO, JSON escaping, Base64, Math)
// ============================================================================

static std::string g_exp_err;

static std::wstring utf8_to_wide(const std::string &s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static FILE *wfopen_write(const std::string &path) {
    std::wstring wp = utf8_to_wide(path);
    return _wfopen(wp.c_str(), L"wb");
}

static bool write_all_bytes(const std::string &path, const uint8_t *data, size_t len) {
    FILE *f = wfopen_write(path);
    if (!f) { g_exp_err = "Cannot create output file: " + path; return false; }
    size_t wr = (len > 0) ? fwrite(data, 1, len, f) : 0;
    fclose(f);
    if (wr != len) { g_exp_err = "Failed writing full output file: " + path; return false; }
    return true;
}

static std::string dir_of(const std::string &path) {
    size_t s = path.find_last_of("/\\");
    return (s == std::string::npos) ? "" : path.substr(0, s);
}

static std::string stem_of(const std::string &path) {
    size_t s = path.find_last_of("/\\");
    std::string base = (s == std::string::npos) ? path : path.substr(s + 1);
    size_t dot = base.find_last_of('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

static std::string json_escape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\b') out += "\\b";
        else if (c == '\f') out += "\\f";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) { char buf[8]; snprintf(buf, sizeof(buf), "\\u%04x", c); out += buf; }
        else out.push_back((char)c);
    }
    return out;
}

static std::string base64_encode(const uint8_t *data, size_t len) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    size_t i = 0;
    while (i + 2 < len) {
        uint32_t v = ((uint32_t)data[i] << 16) | ((uint32_t)data[i+1] << 8) | (uint32_t)data[i+2];
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(tbl[(v >> 6) & 63]);
        out.push_back(tbl[v & 63]);
        i += 3;
    }
    if (i < len) {
        uint32_t v = (uint32_t)data[i] << 16;
        if (i + 1 < len) v |= (uint32_t)data[i+1] << 8;
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back((i + 1 < len) ? tbl[(v >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

static inline float clean_f(float v) {
    return (isfinite(v) && fabsf(v) > 1e-30f) ? v : 0.0f;
}

static void ufbx_mat_to_col16(const ufbx_matrix &m, float out[16]) {
    out[0]  = (float)m.cols[0].x; out[1]  = (float)m.cols[0].y; out[2]  = (float)m.cols[0].z; out[3]  = 0.0f;
    out[4]  = (float)m.cols[1].x; out[5]  = (float)m.cols[1].y; out[6]  = (float)m.cols[1].z; out[7]  = 0.0f;
    out[8]  = (float)m.cols[2].x; out[9]  = (float)m.cols[2].y; out[10] = (float)m.cols[2].z; out[11] = 0.0f;
    out[12] = (float)m.cols[3].x; out[13] = (float)m.cols[3].y; out[14] = (float)m.cols[3].z; out[15] = 1.0f;
}

static void ufbx_transform_point(const ufbx_matrix &m, float x, float y, float z, float &ox, float &oy, float &oz) {
    ox = (float)(m.cols[0].x * x + m.cols[1].x * y + m.cols[2].x * z + m.cols[3].x);
    oy = (float)(m.cols[0].y * x + m.cols[1].y * y + m.cols[2].y * z + m.cols[3].y);
    oz = (float)(m.cols[0].z * x + m.cols[1].z * y + m.cols[2].z * z + m.cols[3].z);
}

static void ufbx_transform_normal(const ufbx_matrix &m, float x, float y, float z, float &ox, float &oy, float &oz) {
    float c[16];
    ufbx_mat_to_col16(m, c);
    float c00 = c[5]*c[10] - c[9]*c[6],  c01 = c[8]*c[6]  - c[4]*c[10], c02 = c[4]*c[9]  - c[8]*c[5];
    float c10 = c[9]*c[2]  - c[1]*c[10], c11 = c[0]*c[10] - c[8]*c[2],  c12 = c[8]*c[1]  - c[0]*c[9];
    float c20 = c[1]*c[6]  - c[5]*c[2],  c21 = c[4]*c[2]  - c[0]*c[6],  c22 = c[0]*c[5]  - c[4]*c[1];
    ox = c00*x + c10*y + c20*z;
    oy = c01*x + c11*y + c21*z;
    oz = c02*x + c12*y + c22*z;
    float l = sqrtf(ox*ox + oy*oy + oz*oz);
    if (l > 1e-7f) { ox /= l; oy /= l; oz /= l; } else { ox = 0.0f; oy = 1.0f; oz = 0.0f; }
}

// ============================================================================
// Staged Scene Graph for Full Animated/Skinned glTF/GLB Export
// ============================================================================

struct ExpNode {
    bool has_matrix = false;
    float mat[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    float tx = 0, ty = 0, tz = 0;
    float qx = 0, qy = 0, qz = 0, qw = 1;
    float sx = 1, sy = 1, sz = 1;
    std::vector<uint32_t> children;
    int32_t mesh_idx = -1;
    int32_t skin_idx = -1;
};

struct ExpSkin {
    std::vector<uint32_t> joints;
    std::vector<float> inv_bind; // 16 floats per joint
    int32_t joint_base = 0;
};

struct ExpChannel {
    uint32_t target_node = 0;
    uint32_t path = 0;   // 0=translation, 1=rotation, 2=scale
    uint32_t interp = 0; // 0=LINEAR, 1=STEP, 2=CUBICSPLINE
    std::vector<float> times;
    std::vector<float> values;
};

struct ExpClip {
    std::string name;
    std::vector<ExpChannel> channels;
};

struct ExpScene {
    std::vector<ExpNode> nodes;
    std::vector<uint32_t> roots;
    std::vector<ExpSkin> skins;
    std::vector<ExpClip> clips;

    void clear() {
        nodes.clear(); roots.clear(); skins.clear(); clips.clear();
    }
};

static ExpScene g_exp_scene;

static void compute_transform_offset(
    const float *posed_pos, size_t pos_len,
    float scale, int32_t ground_center,
    float &out_tx, float &out_ty, float &out_tz
) {
    out_tx = 0.0f; out_ty = 0.0f; out_tz = 0.0f;
    if (!ground_center || pos_len < 3) return;
    size_t vc = pos_len / 3u;
    float min_x = posed_pos[0], max_x = posed_pos[0];
    float min_y = posed_pos[1], max_y = posed_pos[1];
    float min_z = posed_pos[2], max_z = posed_pos[2];
    for (size_t i = 1; i < vc; i++) {
        float x = posed_pos[i*3+0], y = posed_pos[i*3+1], z = posed_pos[i*3+2];
        if (x < min_x) min_x = x; if (x > max_x) max_x = x;
        if (y < min_y) min_y = y; if (y > max_y) max_y = y;
        if (z < min_z) min_z = z; if (z > max_z) max_z = z;
    }
    out_tx = -((min_x + max_x) * 0.5f) * scale;
    out_ty = -min_y * scale;
    out_tz = -((min_z + max_z) * 0.5f) * scale;
}

// ============================================================================
// Populate ExpScene from live FBX (`ufbx_scene`) with 30 FPS TRS keyframe baking
// ============================================================================

static bool populate_scene_from_fbx(ExpScene &es) {
    const ufbx_scene *sc = gv_extra_get_fbx_scene();
    if (!sc || sc->nodes.count == 0) return false;
    es.clear();

    es.nodes.resize(sc->nodes.count);
    for (size_t i = 0; i < sc->nodes.count; i++) {
        const ufbx_node *nd = sc->nodes.data[i];
        ExpNode &en = es.nodes[i];
        en.has_matrix = false;
        en.tx = (float)nd->local_transform.translation.x;
        en.ty = (float)nd->local_transform.translation.y;
        en.tz = (float)nd->local_transform.translation.z;
        en.qx = (float)nd->local_transform.rotation.x;
        en.qy = (float)nd->local_transform.rotation.y;
        en.qz = (float)nd->local_transform.rotation.z;
        en.qw = (float)nd->local_transform.rotation.w;
        float ql = sqrtf(en.qx*en.qx + en.qy*en.qy + en.qz*en.qz + en.qw*en.qw);
        if (ql > 1e-7f) { en.qx /= ql; en.qy /= ql; en.qz /= ql; en.qw /= ql; }
        else { en.qx = 0; en.qy = 0; en.qz = 0; en.qw = 1; }
        en.sx = (float)nd->local_transform.scale.x;
        en.sy = (float)nd->local_transform.scale.y;
        en.sz = (float)nd->local_transform.scale.z;

        for (size_t c = 0; c < nd->children.count; c++) {
            const ufbx_node *ch = nd->children.data[c];
            if (ch) en.children.push_back(ch->typed_id);
        }
        if (!nd->parent) {
            es.roots.push_back((uint32_t)i);
        }
    }

    size_t nskins = gv_extra_get_fbx_skin_count();
    for (size_t si = 0; si < nskins; si++) {
        uint32_t mi = 0, di = 0, jc = 0;
        int32_t jbase = 0;
        if (!gv_extra_get_fbx_skin_info(si, &mi, &di, &jbase, &jc)) continue;
        if (mi >= sc->meshes.count) continue;
        const ufbx_mesh *mesh = sc->meshes.data[mi];
        if (di >= mesh->skin_deformers.count) continue;
        const ufbx_skin_deformer *sd = mesh->skin_deformers.data[di];
        ExpSkin sk;
        sk.joint_base = jbase;
        sk.joints.reserve(jc);
        sk.inv_bind.reserve((size_t)jc * 16u);
        for (uint32_t j = 0; j < jc && j < sd->clusters.count; j++) {
            const ufbx_skin_cluster *cl = sd->clusters.data[j];
            uint32_t jnode = (cl && cl->bone_node) ? cl->bone_node->typed_id : 0u;
            sk.joints.push_back(jnode);
            float ibm[16];
            if (cl) ufbx_mat_to_col16(cl->geometry_to_bone, ibm);
            else { memset(ibm, 0, sizeof(ibm)); ibm[0] = ibm[5] = ibm[10] = ibm[15] = 1.0f; }
            sk.inv_bind.insert(sk.inv_bind.end(), ibm, ibm + 16);
        }
        es.skins.push_back(std::move(sk));
    }

    // Bake every FBX anim_stack at 30 FPS into standard glTF 2.0 TRS channels
    for (size_t ai = 0; ai < sc->anim_stacks.count; ai++) {
        const ufbx_anim_stack *st = sc->anim_stacks.data[ai];
        double t0 = st->time_begin;
        double dur = st->time_end - st->time_begin;
        if (dur < 0.0) dur = 0.0;
        size_t n_frames = (dur > 1e-4) ? (size_t)ceil(dur * 30.0) + 1u : 2u;
        if (n_frames < 2u) n_frames = 2u;
        if (n_frames > 600u) n_frames = 600u;

        std::vector<float> times(n_frames);
        size_t n_nodes = sc->nodes.count;
        std::vector<float> samp_t(n_nodes * n_frames * 3u);
        std::vector<float> samp_r(n_nodes * n_frames * 4u);
        std::vector<float> samp_s(n_nodes * n_frames * 3u);

        for (size_t f = 0; f < n_frames; f++) {
            double frac = (n_frames > 1) ? ((double)f / (double)(n_frames - 1)) : 0.0;
            double eval_t = t0 + dur * frac;
            times[f] = (float)(dur * frac);

            ufbx_evaluate_opts eopts = {0};
            ufbx_scene *ev = ufbx_evaluate_scene(sc, st->anim, eval_t, &eopts, nullptr);
            const ufbx_scene *src = ev ? ev : sc;
            for (size_t ni = 0; ni < n_nodes && ni < src->nodes.count; ni++) {
                const ufbx_transform &tr = src->nodes.data[ni]->local_transform;
                size_t bt = (ni * n_frames + f) * 3u;
                size_t br = (ni * n_frames + f) * 4u;
                samp_t[bt + 0] = (float)tr.translation.x;
                samp_t[bt + 1] = (float)tr.translation.y;
                samp_t[bt + 2] = (float)tr.translation.z;
                float qx = (float)tr.rotation.x, qy = (float)tr.rotation.y;
                float qz = (float)tr.rotation.z, qw = (float)tr.rotation.w;
                float ql = sqrtf(qx*qx + qy*qy + qz*qz + qw*qw);
                if (ql > 1e-7f) { qx /= ql; qy /= ql; qz /= ql; qw /= ql; }
                else { qx = 0; qy = 0; qz = 0; qw = 1; }
                // Align quaternion hemisphere with previous frame to prevent spin flips
                if (f > 0) {
                    size_t pr = (ni * n_frames + (f - 1)) * 4u;
                    float dot = samp_r[pr+0]*qx + samp_r[pr+1]*qy + samp_r[pr+2]*qz + samp_r[pr+3]*qw;
                    if (dot < 0.0f) { qx = -qx; qy = -qy; qz = -qz; qw = -qw; }
                }
                samp_r[br + 0] = qx; samp_r[br + 1] = qy; samp_r[br + 2] = qz; samp_r[br + 3] = qw;
                samp_s[bt + 0] = (float)tr.scale.x;
                samp_s[bt + 1] = (float)tr.scale.y;
                samp_s[bt + 2] = (float)tr.scale.z;
            }
            if (ev) ufbx_free_scene(ev);
        }

        ExpClip clip;
        clip.name = (st->name.length > 0) ? std::string(st->name.data, st->name.length) : ("Clip " + std::to_string(ai + 1));

        for (size_t ni = 0; ni < n_nodes; ni++) {
            const ExpNode &base = es.nodes[ni];
            bool diff_t = false, diff_r = false, diff_s = false;
            for (size_t f = 0; f < n_frames; f++) {
                size_t bt = (ni * n_frames + f) * 3u;
                size_t br = (ni * n_frames + f) * 4u;
                if (fabsf(samp_t[bt+0] - base.tx) > 1e-4f || fabsf(samp_t[bt+1] - base.ty) > 1e-4f || fabsf(samp_t[bt+2] - base.tz) > 1e-4f) diff_t = true;
                float qdot = fabsf(samp_r[br+0]*base.qx + samp_r[br+1]*base.qy + samp_r[br+2]*base.qz + samp_r[br+3]*base.qw);
                if (qdot < 0.99999f) diff_r = true;
                if (fabsf(samp_s[bt+0] - base.sx) > 1e-4f || fabsf(samp_s[bt+1] - base.sy) > 1e-4f || fabsf(samp_s[bt+2] - base.sz) > 1e-4f) diff_s = true;
            }
            if (diff_t) {
                ExpChannel ch; ch.target_node = (uint32_t)ni; ch.path = 0; ch.interp = 0; ch.times = times;
                ch.values.assign(samp_t.begin() + (ni * n_frames) * 3u, samp_t.begin() + ((ni + 1) * n_frames) * 3u);
                clip.channels.push_back(std::move(ch));
            }
            if (diff_r) {
                ExpChannel ch; ch.target_node = (uint32_t)ni; ch.path = 1; ch.interp = 0; ch.times = times;
                ch.values.assign(samp_r.begin() + (ni * n_frames) * 4u, samp_r.begin() + ((ni + 1) * n_frames) * 4u);
                clip.channels.push_back(std::move(ch));
            }
            if (diff_s) {
                ExpChannel ch; ch.target_node = (uint32_t)ni; ch.path = 2; ch.interp = 0; ch.times = times;
                ch.values.assign(samp_s.begin() + (ni * n_frames) * 3u, samp_s.begin() + ((ni + 1) * n_frames) * 3u);
                clip.channels.push_back(std::move(ch));
            }
        }
        if (!clip.channels.empty()) {
            es.clips.push_back(std::move(clip));
        }
    }
    return true;
}

// ============================================================================
// 1. Wavefront OBJ (+ MTL + PNG textures) Exporter
// ============================================================================

static int32_t export_obj(
    const std::string &out_path,
    const float *pos, size_t pos_len,
    const float *norm, size_t norm_len,
    const float *uv, size_t uv_len,
    const uint32_t *idx, size_t idx_len,
    const uint32_t *tri_mats, size_t tm_len,
    const float *mat_data, size_t md_len,
    const int32_t *mat_tex, size_t mt_len,
    float scale, float tx, float ty, float tz
) {
    size_t vc = pos_len / 3u;
    size_t tc = idx_len / 3u;
    if (vc == 0 || tc == 0) { g_exp_err = "No geometry to export"; return 0; }

    std::string dir = dir_of(out_path);
    std::string stem = stem_of(out_path);
    std::string mtl_name = stem + ".mtl";
    std::string mtl_path = dir.empty() ? mtl_name : (dir + "/" + mtl_name);

    // Collect used materials
    size_t n_mats = mt_len;
    std::vector<bool> mat_used(std::max<size_t>(n_mats, 1u), false);
    for (size_t t = 0; t < tc; t++) {
        uint32_t mid = (t < tm_len && tri_mats[t] < n_mats) ? tri_mats[t] : 0u;
        mat_used[mid] = true;
    }

    // Write MTL + PNG textures
    FILE *fm = wfopen_write(mtl_path);
    if (fm) {
        fprintf(fm, "# Exported by PolyCraft 3D\n\n");
        std::unordered_map<int32_t, std::string> tex_files;
        for (size_t m = 0; m < mat_used.size(); m++) {
            if (!mat_used[m]) continue;
            float r = 0.78f, g = 0.78f, b = 0.80f, rough = 0.5f, er = 0, eg = 0, eb = 0;
            if (m * 8u + 7u < md_len) {
                r = mat_data[m*8+0]; g = mat_data[m*8+1]; b = mat_data[m*8+2];
                rough = mat_data[m*8+4];
                er = mat_data[m*8+5]; eg = mat_data[m*8+6]; eb = mat_data[m*8+7];
            }
            float ns = (1.0f - rough) * (1.0f - rough) * 1000.0f;
            if (ns < 1.0f) ns = 1.0f;
            fprintf(fm, "newmtl mat_%zu\n", m);
            fprintf(fm, "Kd %.6f %.6f %.6f\n", clean_f(r), clean_f(g), clean_f(b));
            if (er > 1e-4f || eg > 1e-4f || eb > 1e-4f) {
                fprintf(fm, "Ke %.6f %.6f %.6f\n", clean_f(er), clean_f(eg), clean_f(eb));
            }
            fprintf(fm, "Ns %.2f\n", ns);
            fprintf(fm, "d 1.0\n");
            int32_t tslot = (m < mt_len) ? mat_tex[m] : -1;
            if (tslot >= 0) {
                auto it = tex_files.find(tslot);
                if (it == tex_files.end()) {
                    uint8_t *png = nullptr; size_t png_len = 0;
                    if (gv_tex_encode_png(tslot, &png, &png_len) && png && png_len > 0) {
                        std::string tname = stem + "_tex_" + std::to_string(tslot) + ".png";
                        std::string tpath = dir.empty() ? tname : (dir + "/" + tname);
                        if (write_all_bytes(tpath, png, png_len)) {
                            tex_files[tslot] = tname;
                            it = tex_files.find(tslot);
                        }
                        free(png);
                    }
                }
                if (it != tex_files.end()) {
                    fprintf(fm, "map_Kd %s\n", it->second.c_str());
                }
            }
            fprintf(fm, "\n");
        }
        fclose(fm);
    }

    // Write OBJ
    FILE *fo = wfopen_write(out_path);
    if (!fo) { g_exp_err = "Cannot create OBJ file: " + out_path; return 0; }
    fprintf(fo, "# Exported by PolyCraft 3D\n");
    fprintf(fo, "mtllib %s\n", mtl_name.c_str());

    for (size_t i = 0; i < vc; i++) {
        float x = clean_f(pos[i*3+0] * scale + tx);
        float y = clean_f(pos[i*3+1] * scale + ty);
        float z = clean_f(pos[i*3+2] * scale + tz);
        fprintf(fo, "v %.6f %.6f %.6f\n", x, y, z);
    }
    bool has_uv = (uv_len >= vc * 2u);
    if (has_uv) {
        for (size_t i = 0; i < vc; i++) {
            float u = clean_f(uv[i*2+0]);
            float v = clean_f(1.0f - uv[i*2+1]); // Convert top-left image UV back to OBJ bottom-left V
            fprintf(fo, "vt %.6f %.6f\n", u, v);
        }
    }
    bool has_norm = (norm_len >= vc * 3u);
    if (has_norm) {
        for (size_t i = 0; i < vc; i++) {
            fprintf(fo, "vn %.6f %.6f %.6f\n", clean_f(norm[i*3+0]), clean_f(norm[i*3+1]), clean_f(norm[i*3+2]));
        }
    }

    // Group faces by material for clean OBJ sections
    for (size_t m = 0; m < mat_used.size(); m++) {
        if (!mat_used[m]) continue;
        fprintf(fo, "g mesh_mat_%zu\n", m);
        fprintf(fo, "usemtl mat_%zu\n", m);
        for (size_t t = 0; t < tc; t++) {
            uint32_t mid = (t < tm_len && tri_mats[t] < n_mats) ? tri_mats[t] : 0u;
            if (mid != (uint32_t)m) continue;
            uint32_t a = idx[t*3+0] + 1u;
            uint32_t b = idx[t*3+1] + 1u;
            uint32_t c = idx[t*3+2] + 1u;
            if (has_uv && has_norm) fprintf(fo, "f %u/%u/%u %u/%u/%u %u/%u/%u\n", a, a, a, b, b, b, c, c, c);
            else if (has_norm) fprintf(fo, "f %u//%u %u//%u %u//%u\n", a, a, b, b, c, c);
            else if (has_uv) fprintf(fo, "f %u/%u %u/%u %u/%u\n", a, a, b, b, c, c);
            else fprintf(fo, "f %u %u %u\n", a, b, c);
        }
    }
    fclose(fo);
    return 1;
}

// ============================================================================
// 2. Binary STL Exporter
// ============================================================================

static int32_t export_stl(
    const std::string &out_path,
    const float *pos, size_t pos_len,
    const uint32_t *idx, size_t idx_len,
    float scale, float tx, float ty, float tz
) {
    size_t vc = pos_len / 3u;
    size_t tc = idx_len / 3u;
    if (vc == 0 || tc == 0) { g_exp_err = "No geometry to export"; return 0; }

    FILE *f = wfopen_write(out_path);
    if (!f) { g_exp_err = "Cannot create STL file: " + out_path; return 0; }

    char header[80];
    memset(header, 0, sizeof(header));
    strncpy(header, "Exported by PolyCraft 3D", sizeof(header) - 1);
    fwrite(header, 1, 80, f);
    uint32_t n_tris = (uint32_t)tc;
    fwrite(&n_tris, 4, 1, f);

    uint16_t attr = 0;
    for (size_t t = 0; t < tc; t++) {
        uint32_t i0 = idx[t*3+0], i1 = idx[t*3+1], i2 = idx[t*3+2];
        if (i0 >= vc || i1 >= vc || i2 >= vc) i0 = i1 = i2 = 0;
        float v0[3] = {pos[i0*3+0]*scale + tx, pos[i0*3+1]*scale + ty, pos[i0*3+2]*scale + tz};
        float v1[3] = {pos[i1*3+0]*scale + tx, pos[i1*3+1]*scale + ty, pos[i1*3+2]*scale + tz};
        float v2[3] = {pos[i2*3+0]*scale + tx, pos[i2*3+1]*scale + ty, pos[i2*3+2]*scale + tz};
        float e1[3] = {v1[0]-v0[0], v1[1]-v0[1], v1[2]-v0[2]};
        float e2[3] = {v2[0]-v0[0], v2[1]-v0[1], v2[2]-v0[2]};
        float n[3] = {e1[1]*e2[2] - e1[2]*e2[1], e1[2]*e2[0] - e1[0]*e2[2], e1[0]*e2[1] - e1[1]*e2[0]};
        float l = sqrtf(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
        if (l > 1e-7f) { n[0] /= l; n[1] /= l; n[2] /= l; } else { n[0] = 0; n[1] = 1; n[2] = 0; }
        fwrite(n, 4, 3, f);
        fwrite(v0, 4, 3, f);
        fwrite(v1, 4, 3, f);
        fwrite(v2, 4, 3, f);
        fwrite(&attr, 2, 1, f);
    }
    fclose(f);
    return 1;
}

// ============================================================================
// 3. Binary Little-Endian PLY Exporter
// ============================================================================

static int32_t export_ply(
    const std::string &out_path,
    const float *pos, size_t pos_len,
    const float *norm, size_t norm_len,
    const uint32_t *idx, size_t idx_len,
    float scale, float tx, float ty, float tz
) {
    size_t vc = pos_len / 3u;
    size_t tc = idx_len / 3u;
    if (vc == 0 || tc == 0) { g_exp_err = "No geometry to export"; return 0; }

    FILE *f = wfopen_write(out_path);
    if (!f) { g_exp_err = "Cannot create PLY file: " + out_path; return 0; }

    fprintf(f,
        "ply\n"
        "format binary_little_endian 1.0\n"
        "comment Exported by PolyCraft 3D\n"
        "element vertex %zu\n"
        "property float x\n"
        "property float y\n"
        "property float z\n"
        "property float nx\n"
        "property float ny\n"
        "property float nz\n"
        "element face %zu\n"
        "property list uchar uint vertex_indices\n"
        "end_header\n", vc, tc);

    bool has_n = (norm_len >= vc * 3u);
    for (size_t i = 0; i < vc; i++) {
        float v[6] = {
            clean_f(pos[i*3+0]*scale + tx),
            clean_f(pos[i*3+1]*scale + ty),
            clean_f(pos[i*3+2]*scale + tz),
            has_n ? clean_f(norm[i*3+0]) : 0.0f,
            has_n ? clean_f(norm[i*3+1]) : 1.0f,
            has_n ? clean_f(norm[i*3+2]) : 0.0f,
        };
        fwrite(v, sizeof(float), 6, f);
    }
    uint8_t cnt = 3;
    for (size_t t = 0; t < tc; t++) {
        uint32_t tri[3] = {idx[t*3+0], idx[t*3+1], idx[t*3+2]};
        fwrite(&cnt, 1, 1, f);
        fwrite(tri, sizeof(uint32_t), 3, f);
    }
    fclose(f);
    return 1;
}

// ============================================================================
// 4. glTF 2.0 / GLB Exporter (Full Materials, PNG Textures, Skinning, Animation, Draco)
// ============================================================================

struct GltfBinBuilder {
    std::vector<uint8_t> bin;
    struct Bv { size_t off; size_t len; int target; }; // target: 0=none, 34962=ARRAY, 34963=ELEMENT_ARRAY
    std::vector<Bv> views;
    struct Acc {
        int bv; // -1 for Draco-backed virtual accessors
        int comp_type;
        size_t count;
        std::string type;
        bool has_minmax = false;
        float mn[3] = {0,0,0}, mx[3] = {0,0,0};
        bool has_scalar_mm = false;
        float smin = 0, smax = 0;
    };
    std::vector<Acc> accs;

    int append_bv(const void *data, size_t len, int target) {
        while (bin.size() & 3u) bin.push_back(0);
        size_t off = bin.size();
        const uint8_t *b = (const uint8_t *)data;
        bin.insert(bin.end(), b, b + len);
        int id = (int)views.size();
        views.push_back({off, len, target});
        return id;
    }

    int add_acc(int bv, int comp_type, size_t count, const char *type) {
        int id = (int)accs.size();
        Acc a; a.bv = bv; a.comp_type = comp_type; a.count = count; a.type = type;
        accs.push_back(a);
        return id;
    }
};

struct PrimBucket {
    uint32_t owner_node;
    int32_t skin_base;
    uint32_t mat_id;
    std::vector<float> pos;
    std::vector<float> norm;
    std::vector<float> uv;
    std::vector<uint16_t> joints;
    std::vector<float> weights;
    std::vector<uint32_t> indices;
    std::unordered_map<uint32_t, uint32_t> vmap;
};

static int32_t export_gltf_or_glb(
    const std::string &out_path,
    bool is_glb,
    int32_t include_anim,
    int32_t use_draco,
    int32_t is_fbx_live,
    const float *posed_pos, size_t posed_pos_len,
    const float *posed_norm, size_t posed_norm_len,
    const float *rest_pos, size_t rest_pos_len,
    const float *rest_norm, size_t rest_norm_len,
    const float *uv, size_t uv_len,
    const uint32_t *idx, size_t idx_len,
    const uint32_t *tri_mats, size_t tm_len,
    const float *mat_data, size_t md_len,
    const int32_t *mat_tex, size_t mt_len,
    const uint16_t *joints, size_t joints_len,
    const float *weights, size_t weights_len,
    const uint32_t *vert_node, size_t vn_len,
    const int32_t *vert_skin_base, size_t vs_len,
    float scale, float tx, float ty, float tz
) {
    size_t tc = idx_len / 3u;
    if (tc == 0) { g_exp_err = "No triangle geometry to export"; return 0; }

    ExpScene local_scene;
    bool keep_rig = false;
    const ufbx_scene *fbx_sc = nullptr;

    if (include_anim) {
        if (is_fbx_live) {
            fbx_sc = gv_extra_get_fbx_scene();
            if (fbx_sc && populate_scene_from_fbx(local_scene)) {
                keep_rig = true;
            }
        } else if (!g_exp_scene.nodes.empty()) {
            local_scene = g_exp_scene;
            keep_rig = true;
        }
    }

    const float *src_pos = keep_rig ? rest_pos : posed_pos;
    size_t src_pos_len = keep_rig ? rest_pos_len : posed_pos_len;
    const float *src_norm = keep_rig ? rest_norm : posed_norm;
    size_t src_norm_len = keep_rig ? rest_norm_len : posed_norm_len;
    size_t vc = src_pos_len / 3u;
    if (vc == 0) { g_exp_err = "Empty vertex positions"; return 0; }

    bool has_uv = (uv_len >= vc * 2u);
    bool has_norm = (src_norm_len >= vc * 3u);
    bool has_jw = keep_rig && (joints_len >= vc * 4u) && (weights_len >= vc * 4u);

    // Map skin_base -> skin index in local_scene.skins
    std::unordered_map<int32_t, int32_t> sbase_to_skin;
    for (size_t si = 0; si < local_scene.skins.size(); si++) {
        sbase_to_skin[local_scene.skins[si].joint_base] = (int32_t)si;
    }

    // Group triangles into primitives keyed by (owner_node, skin_base, mat_id)
    std::vector<PrimBucket> buckets;
    std::unordered_map<uint64_t, size_t> bucket_map;

    for (size_t t = 0; t < tc; t++) {
        uint32_t i0 = idx[t*3+0], i1 = idx[t*3+1], i2 = idx[t*3+2];
        if (i0 >= vc || i1 >= vc || i2 >= vc) continue;
        uint32_t mat_id = (t < tm_len && tri_mats[t] < mt_len) ? tri_mats[t] : 0u;
        uint32_t onode = (keep_rig && i0 < vn_len) ? vert_node[i0] : 0u;
        int32_t sbase = (keep_rig && i0 < vs_len) ? vert_skin_base[i0] : -1;
        if (sbase >= 0 && sbase_to_skin.find(sbase) == sbase_to_skin.end()) sbase = -1;

        uint64_t key = ((uint64_t)onode << 40) ^ ((uint64_t)(uint32_t)(sbase + 1) << 20) ^ (uint64_t)mat_id;
        auto bit = bucket_map.find(key);
        size_t bidx = 0;
        if (bit == bucket_map.end()) {
            bidx = buckets.size();
            bucket_map[key] = bidx;
            PrimBucket pb;
            pb.owner_node = onode;
            pb.skin_base = sbase;
            pb.mat_id = mat_id;
            buckets.push_back(std::move(pb));
        } else {
            bidx = bit->second;
        }

        PrimBucket &pb = buckets[bidx];
        uint32_t tri_v[3] = {i0, i1, i2};
        for (int k = 0; k < 3; k++) {
            uint32_t gv = tri_v[k];
            auto vit = pb.vmap.find(gv);
            uint32_t lv = 0;
            if (vit == pb.vmap.end()) {
                lv = (uint32_t)(pb.pos.size() / 3u);
                pb.vmap[gv] = lv;
                float px = src_pos[gv*3+0], py = src_pos[gv*3+1], pz = src_pos[gv*3+2];
                float nx = has_norm ? src_norm[gv*3+0] : 0.0f;
                float ny = has_norm ? src_norm[gv*3+1] : 1.0f;
                float nz = has_norm ? src_norm[gv*3+2] : 0.0f;

                if (!keep_rig) {
                    px = px * scale + tx;
                    py = py * scale + ty;
                    pz = pz * scale + tz;
                } else if (fbx_sc && pb.skin_base < 0 && pb.owner_node < fbx_sc->nodes.count) {
                    // Bake FBX geometric pivot offset into rigid mesh vertices
                    const ufbx_matrix &g2n = fbx_sc->nodes.data[pb.owner_node]->geometry_to_node;
                    float txp, typ, tzp, txn, tyn, tzn;
                    ufbx_transform_point(g2n, px, py, pz, txp, typ, tzp);
                    ufbx_transform_normal(g2n, nx, ny, nz, txn, tyn, tzn);
                    px = txp; py = typ; pz = tzp;
                    nx = txn; ny = tyn; nz = tzn;
                }

                pb.pos.push_back(clean_f(px));
                pb.pos.push_back(clean_f(py));
                pb.pos.push_back(clean_f(pz));
                pb.norm.push_back(clean_f(nx));
                pb.norm.push_back(clean_f(ny));
                pb.norm.push_back(clean_f(nz));
                if (has_uv) {
                    pb.uv.push_back(clean_f(uv[gv*2+0]));
                    pb.uv.push_back(clean_f(uv[gv*2+1]));
                }
                if (has_jw && pb.skin_base >= 0) {
                    pb.joints.push_back(joints[gv*4+0]);
                    pb.joints.push_back(joints[gv*4+1]);
                    pb.joints.push_back(joints[gv*4+2]);
                    pb.joints.push_back(joints[gv*4+3]);
                    float w0 = weights[gv*4+0], w1 = weights[gv*4+1], w2 = weights[gv*4+2], w3 = weights[gv*4+3];
                    float ws = w0 + w1 + w2 + w3;
                    if (ws > 1e-6f) { w0 /= ws; w1 /= ws; w2 /= ws; w3 /= ws; }
                    else { w0 = 1.0f; w1 = w2 = w3 = 0.0f; }
                    pb.weights.push_back(w0);
                    pb.weights.push_back(w1);
                    pb.weights.push_back(w2);
                    pb.weights.push_back(w3);
                }
            } else {
                lv = vit->second;
            }
            pb.indices.push_back(lv);
        }
    }

    if (buckets.empty()) { g_exp_err = "No valid triangles after grouping"; return 0; }

    GltfBinBuilder gb;

    // 1. Encode used PNG textures into bufferViews
    std::unordered_map<int32_t, int> tslot_to_img;
    std::vector<int> img_bvs;
    for (const PrimBucket &pb : buckets) {
        if (pb.mat_id < mt_len && mat_tex[pb.mat_id] >= 0) {
            int32_t ts = mat_tex[pb.mat_id];
            if (tslot_to_img.find(ts) == tslot_to_img.end()) {
                uint8_t *png = nullptr; size_t png_len = 0;
                if (gv_tex_encode_png(ts, &png, &png_len) && png && png_len > 0) {
                    int bv = gb.append_bv(png, png_len, 0);
                    int img_id = (int)img_bvs.size();
                    img_bvs.push_back(bv);
                    tslot_to_img[ts] = img_id;
                    free(png);
                }
            }
        }
    }

    // 2. Map used materials -> glTF material index
    std::unordered_map<uint32_t, int> mat_to_gltf;
    struct GltfMat { float r,g,b,met,rough,er,eg,eb; int tex_id; };
    std::vector<GltfMat> gltf_mats;
    for (const PrimBucket &pb : buckets) {
        if (mat_to_gltf.find(pb.mat_id) == mat_to_gltf.end()) {
            GltfMat gm = {0.78f, 0.78f, 0.80f, 0.05f, 0.5f, 0, 0, 0, -1};
            if ((size_t)pb.mat_id * 8u + 7u < md_len) {
                gm.r = mat_data[pb.mat_id*8+0]; gm.g = mat_data[pb.mat_id*8+1]; gm.b = mat_data[pb.mat_id*8+2];
                gm.met = mat_data[pb.mat_id*8+3]; gm.rough = mat_data[pb.mat_id*8+4];
                gm.er = mat_data[pb.mat_id*8+5]; gm.eg = mat_data[pb.mat_id*8+6]; gm.eb = mat_data[pb.mat_id*8+7];
            }
            if (pb.mat_id < mt_len && mat_tex[pb.mat_id] >= 0) {
                auto it = tslot_to_img.find(mat_tex[pb.mat_id]);
                if (it != tslot_to_img.end()) gm.tex_id = it->second;
            }
            int mid = (int)gltf_mats.size();
            gltf_mats.push_back(gm);
            mat_to_gltf[pb.mat_id] = mid;
        }
    }

    // 3. Build meshes (grouped by (owner_node, skin_base))
    struct GltfPrimJson {
        int pos_acc, norm_acc, uv_acc, joints_acc, weights_acc, idx_acc, mat_idx;
        bool is_draco;
        int draco_bv;
        int32_t draco_uids[5];
    };
    struct GltfMeshJson {
        uint32_t owner_node;
        int32_t skin_idx;
        std::vector<GltfPrimJson> prims;
    };
    std::vector<GltfMeshJson> gltf_meshes;
    std::unordered_map<uint64_t, size_t> mesh_group_map;
    bool actually_used_draco = false;

    for (const PrimBucket &pb : buckets) {
        size_t lvc = pb.pos.size() / 3u;
        size_t lic = pb.indices.size();
        if (lvc == 0 || lic < 3) continue;

        float mn[3] = {pb.pos[0], pb.pos[1], pb.pos[2]};
        float mx[3] = {pb.pos[0], pb.pos[1], pb.pos[2]};
        for (size_t i = 1; i < lvc; i++) {
            for (int c = 0; c < 3; c++) {
                float v = pb.pos[i*3+c];
                if (v < mn[c]) mn[c] = v;
                if (v > mx[c]) mx[c] = v;
            }
        }

        bool is_skinned_prim = (pb.skin_base >= 0 && !pb.joints.empty() && !pb.weights.empty());
        bool prim_has_uv = !pb.uv.empty();

        GltfPrimJson pj;
        pj.mat_idx = mat_to_gltf[pb.mat_id];
        pj.uv_acc = -1; pj.joints_acc = -1; pj.weights_acc = -1;
        pj.is_draco = false; pj.draco_bv = -1;
        for (int k = 0; k < 5; k++) pj.draco_uids[k] = -1;

        bool encoded_draco = false;
        if (use_draco) {
            uint8_t *dbytes = nullptr; size_t dlen = 0;
            int32_t duids[5] = {-1,-1,-1,-1,-1};
            if (gv_draco_encode(
                pb.pos.data(), (uint32_t)lvc,
                pb.norm.data(),
                prim_has_uv ? pb.uv.data() : nullptr,
                is_skinned_prim ? pb.joints.data() : nullptr,
                is_skinned_prim ? pb.weights.data() : nullptr,
                pb.indices.data(), (uint32_t)lic,
                &dbytes, &dlen, duids
            ) && dbytes && dlen > 0) {
                pj.draco_bv = gb.append_bv(dbytes, dlen, 0);
                for (int k = 0; k < 5; k++) pj.draco_uids[k] = duids[k];
                free(dbytes);
                pj.is_draco = true;
                encoded_draco = true;
                actually_used_draco = true;

                pj.pos_acc = gb.add_acc(-1, 5126, lvc, "VEC3");
                gb.accs[pj.pos_acc].has_minmax = true;
                memcpy(gb.accs[pj.pos_acc].mn, mn, 12);
                memcpy(gb.accs[pj.pos_acc].mx, mx, 12);
                pj.norm_acc = gb.add_acc(-1, 5126, lvc, "VEC3");
                if (prim_has_uv) pj.uv_acc = gb.add_acc(-1, 5126, lvc, "VEC2");
                if (is_skinned_prim) {
                    pj.joints_acc = gb.add_acc(-1, 5123, lvc, "VEC4");
                    pj.weights_acc = gb.add_acc(-1, 5126, lvc, "VEC4");
                }
                pj.idx_acc = gb.add_acc(-1, 5125, lic, "SCALAR");
            }
        }

        if (!encoded_draco) {
            int bv_p = gb.append_bv(pb.pos.data(), pb.pos.size() * sizeof(float), 34962);
            pj.pos_acc = gb.add_acc(bv_p, 5126, lvc, "VEC3");
            gb.accs[pj.pos_acc].has_minmax = true;
            memcpy(gb.accs[pj.pos_acc].mn, mn, 12);
            memcpy(gb.accs[pj.pos_acc].mx, mx, 12);

            int bv_n = gb.append_bv(pb.norm.data(), pb.norm.size() * sizeof(float), 34962);
            pj.norm_acc = gb.add_acc(bv_n, 5126, lvc, "VEC3");

            if (prim_has_uv) {
                int bv_u = gb.append_bv(pb.uv.data(), pb.uv.size() * sizeof(float), 34962);
                pj.uv_acc = gb.add_acc(bv_u, 5126, lvc, "VEC2");
            }
            if (is_skinned_prim) {
                int bv_j = gb.append_bv(pb.joints.data(), pb.joints.size() * sizeof(uint16_t), 34962);
                pj.joints_acc = gb.add_acc(bv_j, 5123, lvc, "VEC4");
                int bv_w = gb.append_bv(pb.weights.data(), pb.weights.size() * sizeof(float), 34962);
                pj.weights_acc = gb.add_acc(bv_w, 5126, lvc, "VEC4");
            }
            int bv_i = gb.append_bv(pb.indices.data(), pb.indices.size() * sizeof(uint32_t), 34963);
            pj.idx_acc = gb.add_acc(bv_i, 5125, lic, "SCALAR");
        }

        int32_t skin_idx = -1;
        if (is_skinned_prim) {
            auto sit = sbase_to_skin.find(pb.skin_base);
            if (sit != sbase_to_skin.end()) skin_idx = sit->second;
        }
        uint64_t mkey = keep_rig ? (((uint64_t)pb.owner_node << 32) ^ (uint64_t)(uint32_t)(skin_idx + 1)) : 0ull;
        auto mit = mesh_group_map.find(mkey);
        size_t mix = 0;
        if (mit == mesh_group_map.end()) {
            mix = gltf_meshes.size();
            mesh_group_map[mkey] = mix;
            GltfMeshJson mj;
            mj.owner_node = pb.owner_node;
            mj.skin_idx = skin_idx;
            gltf_meshes.push_back(std::move(mj));
        } else {
            mix = mit->second;
        }
        gltf_meshes[mix].prims.push_back(pj);
    }

    // 4. Attach meshes & skins to nodes, and wrap with transform root if needed
    std::vector<ExpNode> out_nodes;
    std::vector<uint32_t> out_roots;
    if (!keep_rig) {
        ExpNode n;
        n.mesh_idx = 0;
        out_nodes.push_back(n);
        out_roots.push_back(0u);
    } else {
        out_nodes = local_scene.nodes;
        out_roots = local_scene.roots;
        for (size_t mi = 0; mi < gltf_meshes.size(); mi++) {
            uint32_t on = gltf_meshes[mi].owner_node;
            if (on < out_nodes.size() && out_nodes[on].mesh_idx < 0) {
                out_nodes[on].mesh_idx = (int32_t)mi;
                out_nodes[on].skin_idx = gltf_meshes[mi].skin_idx;
            } else {
                // Extra mesh node if multiple skins shared a node
                uint32_t nid = (uint32_t)out_nodes.size();
                ExpNode extra;
                extra.mesh_idx = (int32_t)mi;
                extra.skin_idx = gltf_meshes[mi].skin_idx;
                out_nodes.push_back(extra);
                out_roots.push_back(nid);
            }
        }
        bool need_root_xf = (fabsf(scale - 1.0f) > 1e-5f || fabsf(tx) > 1e-5f || fabsf(ty) > 1e-5f || fabsf(tz) > 1e-5f);
        if (need_root_xf) {
            uint32_t wrapper_id = (uint32_t)out_nodes.size();
            ExpNode w;
            w.tx = tx; w.ty = ty; w.tz = tz;
            w.sx = scale; w.sy = scale; w.sz = scale;
            w.children = out_roots;
            out_nodes.push_back(w);
            out_roots.clear();
            out_roots.push_back(wrapper_id);
        }
    }

    // 5. Append skin inverseBindMatrices accessors
    std::vector<int> skin_ibm_accs;
    if (keep_rig) {
        for (const ExpSkin &sk : local_scene.skins) {
            int acc = -1;
            if (!sk.inv_bind.empty()) {
                int bv = gb.append_bv(sk.inv_bind.data(), sk.inv_bind.size() * sizeof(float), 0);
                acc = gb.add_acc(bv, 5126, sk.joints.size(), "MAT4");
            }
            skin_ibm_accs.push_back(acc);
        }
    }

    // 6. Append animation sampler accessors
    struct AnimSampOut { int in_acc; int out_acc; const char *interp; uint32_t target_node; const char *path; };
    struct AnimClipOut { std::string name; std::vector<AnimSampOut> items; };
    std::vector<AnimClipOut> anim_outs;
    if (keep_rig) {
        for (const ExpClip &cl : local_scene.clips) {
            AnimClipOut aco;
            aco.name = cl.name;
            for (const ExpChannel &ch : cl.channels) {
                if (ch.times.empty() || ch.values.empty()) continue;
                int tbv = gb.append_bv(ch.times.data(), ch.times.size() * sizeof(float), 0);
                int tacc = gb.add_acc(tbv, 5126, ch.times.size(), "SCALAR");
                gb.accs[tacc].has_scalar_mm = true;
                float smin = ch.times[0], smax = ch.times[0];
                for (float tv : ch.times) { if (tv < smin) smin = tv; if (tv > smax) smax = tv; }
                gb.accs[tacc].smin = smin; gb.accs[tacc].smax = smax;

                const char *vtype = (ch.path == 1) ? "VEC4" : "VEC3";
                size_t comps = (ch.path == 1) ? 4u : 3u;
                size_t vcnt = ch.values.size() / comps;
                if (vcnt == 0) continue;
                int vbv = gb.append_bv(ch.values.data(), vcnt * comps * sizeof(float), 0);
                int vacc = gb.add_acc(vbv, 5126, vcnt, vtype);

                const char *istr = (ch.interp == 1) ? "STEP" : ((ch.interp == 2) ? "CUBICSPLINE" : "LINEAR");
                const char *pstr = (ch.path == 1) ? "rotation" : ((ch.path == 2) ? "scale" : "translation");
                aco.items.push_back({tacc, vacc, istr, ch.target_node, pstr});
            }
            if (!aco.items.empty()) anim_outs.push_back(std::move(aco));
        }
    }

    // Pad binary buffer to 4-byte boundary
    while (gb.bin.size() & 3u) gb.bin.push_back(0);

    // 7. Serialize glTF 2.0 JSON
    std::ostringstream js;
    js << std::setprecision(7);
    js << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"PolyCraft 3D\"}";
    if (actually_used_draco) {
        js << ",\"extensionsUsed\":[\"KHR_draco_mesh_compression\"]";
        js << ",\"extensionsRequired\":[\"KHR_draco_mesh_compression\"]";
    }
    js << ",\"scene\":0,\"scenes\":[{\"nodes\":[";
    for (size_t i = 0; i < out_roots.size(); i++) {
        if (i) js << ",";
        js << out_roots[i];
    }
    js << "]}]";

    // Nodes
    js << ",\"nodes\":[";
    for (size_t i = 0; i < out_nodes.size(); i++) {
        if (i) js << ",";
        const ExpNode &n = out_nodes[i];
        js << "{";
        bool first = true;
        auto comma = [&]() { if (!first) js << ","; first = false; };
        if (n.mesh_idx >= 0) { comma(); js << "\"mesh\":" << n.mesh_idx; }
        if (n.skin_idx >= 0) { comma(); js << "\"skin\":" << n.skin_idx; }
        if (!n.children.empty()) {
            comma(); js << "\"children\":[";
            for (size_t c = 0; c < n.children.size(); c++) { if (c) js << ","; js << n.children[c]; }
            js << "]";
        }
        if (n.has_matrix) {
            comma(); js << "\"matrix\":[";
            for (int k = 0; k < 16; k++) { if (k) js << ","; js << clean_f(n.mat[k]); }
            js << "]";
        } else {
            if (fabsf(n.tx) > 1e-6f || fabsf(n.ty) > 1e-6f || fabsf(n.tz) > 1e-6f) {
                comma(); js << "\"translation\":[" << clean_f(n.tx) << "," << clean_f(n.ty) << "," << clean_f(n.tz) << "]";
            }
            if (fabsf(n.qx) > 1e-6f || fabsf(n.qy) > 1e-6f || fabsf(n.qz) > 1e-6f || fabsf(n.qw - 1.0f) > 1e-6f) {
                comma(); js << "\"rotation\":[" << clean_f(n.qx) << "," << clean_f(n.qy) << "," << clean_f(n.qz) << "," << clean_f(n.qw) << "]";
            }
            if (fabsf(n.sx - 1.0f) > 1e-6f || fabsf(n.sy - 1.0f) > 1e-6f || fabsf(n.sz - 1.0f) > 1e-6f) {
                comma(); js << "\"scale\":[" << clean_f(n.sx) << "," << clean_f(n.sy) << "," << clean_f(n.sz) << "]";
            }
        }
        js << "}";
    }
    js << "]";

    // Meshes
    js << ",\"meshes\":[";
    for (size_t mi = 0; mi < gltf_meshes.size(); mi++) {
        if (mi) js << ",";
        js << "{\"primitives\":[";
        const auto &prims = gltf_meshes[mi].prims;
        for (size_t pi = 0; pi < prims.size(); pi++) {
            if (pi) js << ",";
            const GltfPrimJson &p = prims[pi];
            js << "{\"attributes\":{\"POSITION\":" << p.pos_acc << ",\"NORMAL\":" << p.norm_acc;
            if (p.uv_acc >= 0) js << ",\"TEXCOORD_0\":" << p.uv_acc;
            if (p.joints_acc >= 0) js << ",\"JOINTS_0\":" << p.joints_acc;
            if (p.weights_acc >= 0) js << ",\"WEIGHTS_0\":" << p.weights_acc;
            js << "},\"indices\":" << p.idx_acc << ",\"material\":" << p.mat_idx;
            if (p.is_draco) {
                js << ",\"extensions\":{\"KHR_draco_mesh_compression\":{\"bufferView\":" << p.draco_bv << ",\"attributes\":{";
                js << "\"POSITION\":" << p.draco_uids[0];
                if (p.draco_uids[1] >= 0) js << ",\"NORMAL\":" << p.draco_uids[1];
                if (p.draco_uids[2] >= 0) js << ",\"TEXCOORD_0\":" << p.draco_uids[2];
                if (p.draco_uids[3] >= 0) js << ",\"JOINTS_0\":" << p.draco_uids[3];
                if (p.draco_uids[4] >= 0) js << ",\"WEIGHTS_0\":" << p.draco_uids[4];
                js << "}}}";
            }
            js << "}";
        }
        js << "]}";
    }
    js << "]";

    // Materials
    js << ",\"materials\":[";
    for (size_t i = 0; i < gltf_mats.size(); i++) {
        if (i) js << ",";
        const GltfMat &m = gltf_mats[i];
        js << "{\"pbrMetallicRoughness\":{\"baseColorFactor\":["
           << clean_f(m.r) << "," << clean_f(m.g) << "," << clean_f(m.b) << ",1.0]"
           << ",\"metallicFactor\":" << clean_f(m.met)
           << ",\"roughnessFactor\":" << clean_f(m.rough);
        if (m.tex_id >= 0) js << ",\"baseColorTexture\":{\"index\":" << m.tex_id << "}";
        js << "}";
        if (m.er > 1e-4f || m.eg > 1e-4f || m.eb > 1e-4f) {
            js << ",\"emissiveFactor\":[" << clean_f(m.er) << "," << clean_f(m.eg) << "," << clean_f(m.eb) << "]";
        }
        js << "}";
    }
    js << "]";

    // Textures & Images
    if (!img_bvs.empty()) {
        js << ",\"textures\":[";
        for (size_t i = 0; i < img_bvs.size(); i++) {
            if (i) js << ",";
            js << "{\"source\":" << i << "}";
        }
        js << "],\"images\":[";
        for (size_t i = 0; i < img_bvs.size(); i++) {
            if (i) js << ",";
            js << "{\"bufferView\":" << img_bvs[i] << ",\"mimeType\":\"image/png\"}";
        }
        js << "]";
    }

    // Skins
    if (keep_rig && !local_scene.skins.empty()) {
        js << ",\"skins\":[";
        for (size_t si = 0; si < local_scene.skins.size(); si++) {
            if (si) js << ",";
            const ExpSkin &sk = local_scene.skins[si];
            js << "{\"joints\":[";
            for (size_t j = 0; j < sk.joints.size(); j++) { if (j) js << ","; js << sk.joints[j]; }
            js << "]";
            if (skin_ibm_accs[si] >= 0) js << ",\"inverseBindMatrices\":" << skin_ibm_accs[si];
            js << "}";
        }
        js << "]";
    }

    // Animations
    if (!anim_outs.empty()) {
        js << ",\"animations\":[";
        for (size_t ai = 0; ai < anim_outs.size(); ai++) {
            if (ai) js << ",";
            const AnimClipOut &ac = anim_outs[ai];
            js << "{\"name\":\"" << json_escape(ac.name) << "\",\"samplers\":[";
            for (size_t k = 0; k < ac.items.size(); k++) {
                if (k) js << ",";
                js << "{\"input\":" << ac.items[k].in_acc << ",\"output\":" << ac.items[k].out_acc
                   << ",\"interpolation\":\"" << ac.items[k].interp << "\"}";
            }
            js << "],\"channels\":[";
            for (size_t k = 0; k < ac.items.size(); k++) {
                if (k) js << ",";
                js << "{\"sampler\":" << k << ",\"target\":{\"node\":" << ac.items[k].target_node
                   << ",\"path\":\"" << ac.items[k].path << "\"}}";
            }
            js << "]}";
        }
        js << "]";
    }

    // Accessors
    js << ",\"accessors\":[";
    for (size_t i = 0; i < gb.accs.size(); i++) {
        if (i) js << ",";
        const auto &a = gb.accs[i];
        js << "{";
        if (a.bv >= 0) js << "\"bufferView\":" << a.bv << ",";
        js << "\"componentType\":" << a.comp_type << ",\"count\":" << a.count << ",\"type\":\"" << a.type << "\"";
        if (a.has_minmax) {
            js << ",\"min\":[" << clean_f(a.mn[0]) << "," << clean_f(a.mn[1]) << "," << clean_f(a.mn[2]) << "]"
               << ",\"max\":[" << clean_f(a.mx[0]) << "," << clean_f(a.mx[1]) << "," << clean_f(a.mx[2]) << "]";
        } else if (a.has_scalar_mm) {
            js << ",\"min\":[" << clean_f(a.smin) << "],\"max\":[" << clean_f(a.smax) << "]";
        }
        js << "}";
    }
    js << "]";

    // BufferViews
    js << ",\"bufferViews\":[";
    for (size_t i = 0; i < gb.views.size(); i++) {
        if (i) js << ",";
        const auto &v = gb.views[i];
        js << "{\"buffer\":0,\"byteOffset\":" << v.off << ",\"byteLength\":" << v.len;
        if (v.target != 0) js << ",\"target\":" << v.target;
        js << "}";
    }
    js << "]";

    // Buffer
    if (is_glb) {
        js << ",\"buffers\":[{\"byteLength\":" << gb.bin.size() << "}]}";
        std::string jstr = js.str();
        while (jstr.size() & 3u) jstr.push_back(' ');

        uint32_t jlen = (uint32_t)jstr.size();
        uint32_t blen = (uint32_t)gb.bin.size();
        uint32_t total = 12u + 8u + jlen + 8u + blen;
        uint32_t hdr[3] = {0x46546C67u, 2u, total};
        uint32_t jhdr[2] = {jlen, 0x4E4F534Au};
        uint32_t bhdr[2] = {blen, 0x004E4942u};

        FILE *f = wfopen_write(out_path);
        if (!f) { g_exp_err = "Cannot create GLB file: " + out_path; return 0; }
        fwrite(hdr, 4, 3, f);
        fwrite(jhdr, 4, 2, f);
        fwrite(jstr.data(), 1, jstr.size(), f);
        fwrite(bhdr, 4, 2, f);
        if (!gb.bin.empty()) fwrite(gb.bin.data(), 1, gb.bin.size(), f);
        fclose(f);
        return 1;
    } else {
        std::string b64 = base64_encode(gb.bin.data(), gb.bin.size());
        js << ",\"buffers\":[{\"byteLength\":" << gb.bin.size()
           << ",\"uri\":\"data:application/octet-stream;base64," << b64 << "\"}]}";
        std::string jstr = js.str();
        return write_all_bytes(out_path, (const uint8_t *)jstr.data(), jstr.size()) ? 1 : 0;
    }
}

// ============================================================================
// Exported C ABI for Blood (`NativeWin`)
// ============================================================================

extern "C" {

int32_t gv_exp_last_error(uint8_t *out, size_t cap) {
    if (!out || cap == 0 || g_exp_err.empty()) return 0;
    size_t n = std::min(cap, g_exp_err.size());
    memcpy(out, g_exp_err.data(), n);
    return (int32_t)n;
}

void gv_exp_scene_clear(void) {
    g_exp_scene.clear();
}

void gv_exp_scene_add_node(
    int32_t has_matrix, const float *mat16, size_t mlen,
    float tx, float ty, float tz,
    float qx, float qy, float qz, float qw,
    float sx, float sy, float sz,
    const uint32_t *children, size_t ch_len
) {
    ExpNode n;
    n.has_matrix = (has_matrix != 0);
    if (mat16 && mlen >= 16) memcpy(n.mat, mat16, 16 * sizeof(float));
    n.tx = tx; n.ty = ty; n.tz = tz;
    n.qx = qx; n.qy = qy; n.qz = qz; n.qw = qw;
    n.sx = sx; n.sy = sy; n.sz = sz;
    if (children && ch_len > 0) n.children.assign(children, children + ch_len);
    g_exp_scene.nodes.push_back(std::move(n));
}

void gv_exp_scene_set_roots(const uint32_t *roots, size_t rlen) {
    g_exp_scene.roots.clear();
    if (roots && rlen > 0) g_exp_scene.roots.assign(roots, roots + rlen);
}

void gv_exp_scene_add_skin(
    const uint32_t *joints, size_t jlen,
    const float *inv_bind, size_t ib_len,
    int32_t joint_base
) {
    ExpSkin sk;
    sk.joint_base = joint_base;
    if (joints && jlen > 0) sk.joints.assign(joints, joints + jlen);
    if (inv_bind && ib_len > 0) sk.inv_bind.assign(inv_bind, inv_bind + ib_len);
    g_exp_scene.skins.push_back(std::move(sk));
}

int32_t gv_exp_scene_add_clip(const uint8_t *name, size_t nlen) {
    ExpClip c;
    c.name = (name && nlen > 0) ? std::string((const char *)name, nlen) : ("Clip " + std::to_string(g_exp_scene.clips.size() + 1));
    int32_t id = (int32_t)g_exp_scene.clips.size();
    g_exp_scene.clips.push_back(std::move(c));
    return id;
}

void gv_exp_scene_add_channel(
    uint32_t clip_idx, uint32_t target_node, uint32_t path, uint32_t interp,
    const float *times, size_t tlen,
    const float *vals, size_t vlen
) {
    if (clip_idx >= g_exp_scene.clips.size()) return;
    ExpChannel ch;
    ch.target_node = target_node;
    ch.path = path;
    ch.interp = interp;
    if (times && tlen > 0) ch.times.assign(times, times + tlen);
    if (vals && vlen > 0) ch.values.assign(vals, vals + vlen);
    g_exp_scene.clips[clip_idx].channels.push_back(std::move(ch));
}

int32_t gv_export_model(
    const uint8_t *out_path_utf8, size_t path_len,
    int32_t fmt_id,
    int32_t include_anim,
    int32_t use_draco,
    int32_t is_fbx_live,
    float scale,
    int32_t ground_center,
    const float *posed_pos, size_t posed_pos_len,
    const float *posed_norm, size_t posed_norm_len,
    const float *rest_pos, size_t rest_pos_len,
    const float *rest_norm, size_t rest_norm_len,
    const float *uv, size_t uv_len,
    const uint32_t *idx, size_t idx_len,
    const uint32_t *tri_mats, size_t tm_len,
    const float *mat_data, size_t md_len,
    const int32_t *mat_tex, size_t mt_len,
    const uint16_t *joints, size_t joints_len,
    const float *weights, size_t weights_len,
    const uint32_t *vert_node, size_t vn_len,
    const int32_t *vert_skin_base, size_t vs_len
) {
    g_exp_err.clear();
    if (!out_path_utf8 || path_len == 0) { g_exp_err = "Empty output path"; return 0; }
    std::string out_path((const char *)out_path_utf8, path_len);
    if (!(scale > 0.0f && isfinite(scale))) scale = 1.0f;

    float tx = 0.0f, ty = 0.0f, tz = 0.0f;
    compute_transform_offset(posed_pos, posed_pos_len, scale, ground_center, tx, ty, tz);

    switch (fmt_id) {
        case 0: // GLB
            return export_gltf_or_glb(
                out_path, true, include_anim, use_draco, is_fbx_live,
                posed_pos, posed_pos_len, posed_norm, posed_norm_len,
                rest_pos, rest_pos_len, rest_norm, rest_norm_len,
                uv, uv_len, idx, idx_len, tri_mats, tm_len,
                mat_data, md_len, mat_tex, mt_len,
                joints, joints_len, weights, weights_len,
                vert_node, vn_len, vert_skin_base, vs_len,
                scale, tx, ty, tz
            );
        case 1: // glTF JSON
            return export_gltf_or_glb(
                out_path, false, include_anim, use_draco, is_fbx_live,
                posed_pos, posed_pos_len, posed_norm, posed_norm_len,
                rest_pos, rest_pos_len, rest_norm, rest_norm_len,
                uv, uv_len, idx, idx_len, tri_mats, tm_len,
                mat_data, md_len, mat_tex, mt_len,
                joints, joints_len, weights, weights_len,
                vert_node, vn_len, vert_skin_base, vs_len,
                scale, tx, ty, tz
            );
        case 2: // OBJ + MTL + PNG
            return export_obj(
                out_path, posed_pos, posed_pos_len, posed_norm, posed_norm_len,
                uv, uv_len, idx, idx_len, tri_mats, tm_len,
                mat_data, md_len, mat_tex, mt_len, scale, tx, ty, tz
            );
        case 3: // Binary STL
            return export_stl(out_path, posed_pos, posed_pos_len, idx, idx_len, scale, tx, ty, tz);
        case 4: // Binary PLY
            return export_ply(out_path, posed_pos, posed_pos_len, posed_norm, posed_norm_len, idx, idx_len, scale, tx, ty, tz);
        default:
            g_exp_err = "Unknown export format id";
            return 0;
    }
}

} // extern "C"
