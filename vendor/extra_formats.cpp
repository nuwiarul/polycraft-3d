// Multi-format 3D model loader bridge for Blood 3D Model Viewer:
//  - Autodesk FBX (.fbx, Binary & ASCII, skins, multi-clip animations, embedded/external textures) via ufbx
//  - Wavefront OBJ (.obj + .mtl materials & textures)
//  - STL (.stl, Binary & ASCII)
//  - Stanford PLY (.ply, ASCII & Binary Little-Endian)

#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>

#include "ufbx.h"

extern "C" {
    void gv_tex_clear(void);
    int32_t gv_tex_add_encoded(const uint8_t *data, size_t len);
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
    );
}

// ============================================================================
// Persistent staged result & live FBX scene for real-time animation evaluation
// ============================================================================

struct FbxSkinRef {
    uint32_t mesh_idx;
    uint32_t deformer_idx;
    int32_t joint_base;
    uint32_t joint_count;
};

struct StagedModel {
    std::vector<float> rest_pos;
    std::vector<float> rest_norm;
    std::vector<float> uvs;
    std::vector<uint32_t> indices;
    std::vector<uint32_t> tri_mats;
    std::vector<float> mat_data;  // 8 floats per mat
    std::vector<int32_t> mat_tex; // tex slot per mat (-1 = none)
    std::vector<uint16_t> joints;
    std::vector<float> weights;
    std::vector<uint32_t> vert_node;
    std::vector<int32_t> vert_skin_base;

    uint32_t node_count = 0;
    uint32_t mesh_count = 0;
    uint32_t mat_count = 0;
    uint32_t tex_count = 0;
    uint32_t joint_count = 0;
    uint32_t flags = 0; // bit 0: has_skinning, bit 1: fbx_live_eval
    std::string format_label;
};

static StagedModel g_staged;
static ufbx_scene *g_fbx = nullptr;
static std::vector<FbxSkinRef> g_fbx_skins;
static std::vector<float> g_fbx_node_mats;
static std::vector<float> g_fbx_joint_mats;
static std::string g_last_err;

static void clear_staged(void) {
    g_staged = StagedModel();
    g_fbx_skins.clear();
    if (g_fbx) {
        ufbx_free_scene(g_fbx);
        g_fbx = nullptr;
    }
    g_last_err.clear();
}

static std::string lower_ext(const std::string &path) {
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return "";
    std::string e = path.substr(dot);
    for (char &c : e) c = (char)tolower((unsigned char)c);
    return e;
}

static std::string dir_of(const std::string &path) {
    size_t s = path.find_last_of("/\\");
    return (s == std::string::npos) ? "" : path.substr(0, s);
}

static bool read_file_bytes(const std::string &path, std::vector<uint8_t> &out) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); return false; }
    fseek(f, 0, SEEK_SET);
    out.resize((size_t)sz);
    size_t rd = fread(out.data(), 1, (size_t)sz, f);
    fclose(f);
    out.resize(rd);
    return rd > 0;
}

static int32_t load_texture_from_disk(const std::string &base_dir, const std::string &rel_or_abs) {
    if (rel_or_abs.empty()) return -1;
    std::vector<uint8_t> bytes;
    if (read_file_bytes(rel_or_abs, bytes)) {
        return gv_tex_add_encoded(bytes.data(), bytes.size());
    }
    if (!base_dir.empty()) {
        std::string p1 = base_dir + "/" + rel_or_abs;
        if (read_file_bytes(p1, bytes)) return gv_tex_add_encoded(bytes.data(), bytes.size());
        // Try basename in base_dir
        size_t s = rel_or_abs.find_last_of("/\\");
        if (s != std::string::npos) {
            std::string p2 = base_dir + "/" + rel_or_abs.substr(s + 1);
            if (read_file_bytes(p2, bytes)) return gv_tex_add_encoded(bytes.data(), bytes.size());
        }
    }
    return -1;
}

static void ufbx_mat_to_col16(const ufbx_matrix &m, float out[16]) {
    out[0]  = (float)m.cols[0].x; out[1]  = (float)m.cols[0].y; out[2]  = (float)m.cols[0].z; out[3]  = 0.0f;
    out[4]  = (float)m.cols[1].x; out[5]  = (float)m.cols[1].y; out[6]  = (float)m.cols[1].z; out[7]  = 0.0f;
    out[8]  = (float)m.cols[2].x; out[9]  = (float)m.cols[2].y; out[10] = (float)m.cols[2].z; out[11] = 0.0f;
    out[12] = (float)m.cols[3].x; out[13] = (float)m.cols[3].y; out[14] = (float)m.cols[3].z; out[15] = 1.0f;
}

static void compute_smooth_normals(StagedModel &m) {
    size_t vc = m.rest_pos.size() / 3u;
    m.rest_norm.assign(vc * 3u, 0.0f);
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        uint32_t a = m.indices[i], b = m.indices[i + 1], c = m.indices[i + 2];
        if (a >= vc || b >= vc || c >= vc) continue;
        float e1x = m.rest_pos[b*3+0] - m.rest_pos[a*3+0];
        float e1y = m.rest_pos[b*3+1] - m.rest_pos[a*3+1];
        float e1z = m.rest_pos[b*3+2] - m.rest_pos[a*3+2];
        float e2x = m.rest_pos[c*3+0] - m.rest_pos[a*3+0];
        float e2y = m.rest_pos[c*3+1] - m.rest_pos[a*3+1];
        float e2z = m.rest_pos[c*3+2] - m.rest_pos[a*3+2];
        float nx = e1y*e2z - e1z*e2y;
        float ny = e1z*e2x - e1x*e2z;
        float nz = e1x*e2y - e1y*e2x;
        m.rest_norm[a*3+0] += nx; m.rest_norm[a*3+1] += ny; m.rest_norm[a*3+2] += nz;
        m.rest_norm[b*3+0] += nx; m.rest_norm[b*3+1] += ny; m.rest_norm[b*3+2] += nz;
        m.rest_norm[c*3+0] += nx; m.rest_norm[c*3+1] += ny; m.rest_norm[c*3+2] += nz;
    }
    for (size_t v = 0; v < vc; v++) {
        float nx = m.rest_norm[v*3+0], ny = m.rest_norm[v*3+1], nz = m.rest_norm[v*3+2];
        float l = sqrtf(nx*nx + ny*ny + nz*nz);
        if (l > 1e-7f) { m.rest_norm[v*3+0] = nx/l; m.rest_norm[v*3+1] = ny/l; m.rest_norm[v*3+2] = nz/l; }
        else { m.rest_norm[v*3+0] = 0.0f; m.rest_norm[v*3+1] = 1.0f; m.rest_norm[v*3+2] = 0.0f; }
    }
}

// ============================================================================
// 1. Autodesk FBX Loader (via ufbx)
// ============================================================================

static int32_t load_fbx_texture(const std::string &base_dir, const ufbx_texture *tex,
                                std::unordered_map<const ufbx_texture *, int32_t> &cache,
                                uint32_t &tex_count) {
    if (!tex) return -1;
    auto it = cache.find(tex);
    if (it != cache.end()) return it->second;

    int32_t slot = -1;
    if (tex->content.size > 0 && tex->content.data != nullptr) {
        slot = gv_tex_add_encoded((const uint8_t *)tex->content.data, tex->content.size);
    }
    if (slot < 0 && tex->filename.length > 0) {
        slot = load_texture_from_disk(base_dir, std::string(tex->filename.data, tex->filename.length));
    }
    if (slot < 0 && tex->relative_filename.length > 0) {
        slot = load_texture_from_disk(base_dir, std::string(tex->relative_filename.data, tex->relative_filename.length));
    }
    if (slot >= 0) tex_count++;
    cache[tex] = slot;
    return slot;
}

static int32_t load_fbx_file(const std::string &path) {
    ufbx_load_opts opts = {0};
    opts.target_axes = ufbx_axes_right_handed_y_up;
    opts.target_unit_meters = 1.0;
    opts.generate_missing_normals = true;
    opts.load_external_files = true;

    ufbx_error err = {0};
    ufbx_scene *sc = ufbx_load_file(path.c_str(), &opts, &err);
    if (!sc) {
        g_last_err = std::string("FBX load failed: ") + (err.description.length ? err.description.data : "invalid FBX");
        return 0;
    }

    g_fbx = sc;
    std::string base_dir = dir_of(path);
    gv_tex_clear();

    // Default material slot 0
    g_staged.mat_data = {0.76f, 0.78f, 0.82f, 0.05f, 0.45f, 0.0f, 0.0f, 0.0f};
    g_staged.mat_tex = {-1};

    std::unordered_map<const ufbx_material *, uint32_t> mat_map;
    std::unordered_map<const ufbx_texture *, int32_t> tex_cache;

    for (size_t i = 0; i < sc->materials.count; i++) {
        const ufbx_material *m = sc->materials.data[i];
        float r = 0.8f, g = 0.8f, b = 0.8f;
        float met = 0.0f, rough = 0.55f;
        float er = 0.0f, eg = 0.0f, eb = 0.0f;
        int32_t tslot = -1;

        if (m->pbr.base_color.has_value) {
            r = (float)m->pbr.base_color.value_vec3.x;
            g = (float)m->pbr.base_color.value_vec3.y;
            b = (float)m->pbr.base_color.value_vec3.z;
        } else if (m->fbx.diffuse_color.has_value) {
            r = (float)m->fbx.diffuse_color.value_vec3.x;
            g = (float)m->fbx.diffuse_color.value_vec3.y;
            b = (float)m->fbx.diffuse_color.value_vec3.z;
        }
        if (m->pbr.metalness.has_value) met = (float)m->pbr.metalness.value_real;
        if (m->pbr.roughness.has_value) rough = (float)m->pbr.roughness.value_real;
        if (m->pbr.emission_color.has_value && m->pbr.emission_factor.has_value) {
            float ef = (float)m->pbr.emission_factor.value_real;
            er = (float)m->pbr.emission_color.value_vec3.x * ef;
            eg = (float)m->pbr.emission_color.value_vec3.y * ef;
            eb = (float)m->pbr.emission_color.value_vec3.z * ef;
        }

        const ufbx_texture *t = m->pbr.base_color.texture ? m->pbr.base_color.texture : m->fbx.diffuse_color.texture;
        tslot = load_fbx_texture(base_dir, t, tex_cache, g_staged.tex_count);
        if (tslot >= 0 && r < 0.02f && g < 0.02f && b < 0.02f) { r = g = b = 1.0f; }

        uint32_t slot_id = (uint32_t)(g_staged.mat_tex.size());
        g_staged.mat_data.insert(g_staged.mat_data.end(), {r, g, b, met, rough, er, eg, eb});
        g_staged.mat_tex.push_back(tslot);
        mat_map[m] = slot_id;
        g_staged.mat_count++;
    }

    // Collect skins per mesh
    std::unordered_map<const ufbx_mesh *, int32_t> mesh_skin_base;
    uint32_t total_joints = 0;
    for (size_t mi = 0; mi < sc->meshes.count; mi++) {
        const ufbx_mesh *mesh = sc->meshes.data[mi];
        if (mesh->skin_deformers.count > 0) {
            const ufbx_skin_deformer *sd = mesh->skin_deformers.data[0];
            if (sd && sd->clusters.count > 0) {
                FbxSkinRef ref;
                ref.mesh_idx = (uint32_t)mi;
                ref.deformer_idx = 0;
                ref.joint_base = (int32_t)total_joints;
                ref.joint_count = (uint32_t)sd->clusters.count;
                g_fbx_skins.push_back(ref);
                mesh_skin_base[mesh] = ref.joint_base;
                total_joints += ref.joint_count;
            }
        }
    }
    g_staged.joint_count = total_joints;

    // Emit every mesh node
    std::vector<uint32_t> tri_buf;
    for (size_t ni = 0; ni < sc->nodes.count; ni++) {
        const ufbx_node *node = sc->nodes.data[ni];
        if (!node->mesh) continue;
        const ufbx_mesh *mesh = node->mesh;
        int32_t sbase = -1;
        const ufbx_skin_deformer *skin = nullptr;
        auto sit = mesh_skin_base.find(mesh);
        if (sit != mesh_skin_base.end() && mesh->skin_deformers.count > 0) {
            sbase = sit->second;
            skin = mesh->skin_deformers.data[0];
            g_staged.flags |= 1u;
        }

        // Precompute up to 4 top-weighted bone clusters per control-point vertex
        std::vector<uint16_t> cp_j;
        std::vector<float> cp_w;
        if (skin) {
            cp_j.assign(mesh->num_vertices * 4u, 0u);
            cp_w.assign(mesh->num_vertices * 4u, 0.0f);
            for (size_t vi = 0; vi < mesh->num_vertices; vi++) {
                ufbx_skin_vertex sv = skin->vertices.data[vi];
                uint32_t n = sv.num_weights;
                struct JW { uint16_t j; float w; };
                JW best[4] = {{0,0},{0,0},{0,0},{0,0}};
                for (uint32_t k = 0; k < n; k++) {
                    ufbx_skin_weight sw = skin->weights.data[sv.weight_begin + k];
                    float w = (float)sw.weight;
                    if (w <= 0.0f) continue;
                    // Insert into top-4 sorted descending
                    for (int s = 0; s < 4; s++) {
                        if (w > best[s].w) {
                            for (int d = 3; d > s; d--) best[d] = best[d - 1];
                            best[s].j = (uint16_t)sw.cluster_index;
                            best[s].w = w;
                            break;
                        }
                    }
                }
                float wsum = best[0].w + best[1].w + best[2].w + best[3].w;
                float inv = (wsum > 1e-6f) ? (1.0f / wsum) : 0.0f;
                for (int s = 0; s < 4; s++) {
                    cp_j[vi * 4u + s] = best[s].j;
                    cp_w[vi * 4u + s] = best[s].w * inv;
                }
            }
        }

        tri_buf.resize(mesh->max_face_triangles * 3u);
        for (size_t fi = 0; fi < mesh->faces.count; fi++) {
            ufbx_face face = mesh->faces.data[fi];
            uint32_t num_tris = ufbx_triangulate_face(tri_buf.data(), tri_buf.size(), mesh, face);

            uint32_t mat_id = 0;
            if (mesh->face_material.count > fi) {
                uint32_t m_local = mesh->face_material.data[fi];
                if (m_local < node->materials.count && node->materials.data[m_local]) {
                    auto mit = mat_map.find(node->materials.data[m_local]);
                    if (mit != mat_map.end()) mat_id = mit->second;
                } else if (m_local < mesh->materials.count && mesh->materials.data[m_local]) {
                    auto mit = mat_map.find(mesh->materials.data[m_local]);
                    if (mit != mat_map.end()) mat_id = mit->second;
                }
            } else if (node->materials.count > 0 && node->materials.data[0]) {
                auto mit = mat_map.find(node->materials.data[0]);
                if (mit != mat_map.end()) mat_id = mit->second;
            }

            for (uint32_t ti = 0; ti < num_tris; ti++) {
                uint32_t base_v = (uint32_t)(g_staged.rest_pos.size() / 3u);
                for (uint32_t k = 0; k < 3; k++) {
                    uint32_t ix = tri_buf[ti * 3u + k];
                    ufbx_vec3 p = ufbx_get_vertex_vec3(&mesh->vertex_position, ix);
                    ufbx_vec3 n = mesh->vertex_normal.exists ? ufbx_get_vertex_vec3(&mesh->vertex_normal, ix) : ufbx_vec3{0, 1, 0};
                    ufbx_vec2 uv = mesh->vertex_uv.exists ? ufbx_get_vertex_vec2(&mesh->vertex_uv, ix) : ufbx_vec2{0, 0};
                    // Flip V for FBX bottom-left UVs -> top-left image coordinates
                    float tv = 1.0f - (float)uv.y;

                    g_staged.rest_pos.push_back((float)p.x);
                    g_staged.rest_pos.push_back((float)p.y);
                    g_staged.rest_pos.push_back((float)p.z);
                    g_staged.rest_norm.push_back((float)n.x);
                    g_staged.rest_norm.push_back((float)n.y);
                    g_staged.rest_norm.push_back((float)n.z);
                    g_staged.uvs.push_back((float)uv.x);
                    g_staged.uvs.push_back(tv);
                    g_staged.vert_node.push_back((uint32_t)ni);
                    g_staged.vert_skin_base.push_back(sbase);

                    if (skin) {
                        uint32_t cp = mesh->vertex_indices.data[ix];
                        for (int s = 0; s < 4; s++) {
                            g_staged.joints.push_back(cp_j[cp * 4u + s]);
                            g_staged.weights.push_back(cp_w[cp * 4u + s]);
                        }
                    } else {
                        for (int s = 0; s < 4; s++) {
                            g_staged.joints.push_back(0u);
                            g_staged.weights.push_back(0.0f);
                        }
                    }
                    g_staged.indices.push_back(base_v + k);
                }
                g_staged.tri_mats.push_back(mat_id);
            }
        }
    }

    if (g_staged.indices.size() < 3) {
        g_last_err = "No 3D triangle geometry found in FBX file";
        clear_staged();
        return 0;
    }

    g_staged.node_count = (uint32_t)sc->nodes.count;
    g_staged.mesh_count = (uint32_t)sc->meshes.count;
    g_staged.flags |= 2u; // live FBX pose evaluation
    if (sc->anim_stacks.count > 0) g_staged.format_label = "FBX (Animated)";
    else if (g_staged.flags & 1u) g_staged.format_label = "FBX (Skinned)";
    else g_staged.format_label = "Autodesk FBX";
    return 1;
}

// ============================================================================
// 2. Wavefront OBJ (+ MTL) Loader
// ============================================================================

static void parse_mtl_file(const std::string &base_dir, const std::string &mtl_rel,
                           std::unordered_map<std::string, uint32_t> &mtl_map) {
    std::string full = base_dir.empty() ? mtl_rel : (base_dir + "/" + mtl_rel);
    FILE *f = fopen(full.c_str(), "rb");
    if (!f) return;

    char line[2048];
    int32_t cur_slot = -1;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\r' || *p == '\n' || *p == '\0') continue;

        if (strncmp(p, "newmtl ", 7) == 0 || strncmp(p, "newmtl\t", 7) == 0) {
            char name[512] = {0};
            if (sscanf(p + 7, "%511s", name) == 1) {
                uint32_t slot = (uint32_t)g_staged.mat_tex.size();
                g_staged.mat_data.insert(g_staged.mat_data.end(), {0.8f, 0.8f, 0.8f, 0.0f, 0.55f, 0.0f, 0.0f, 0.0f});
                g_staged.mat_tex.push_back(-1);
                mtl_map[name] = slot;
                cur_slot = (int32_t)slot;
                g_staged.mat_count++;
            }
        } else if (cur_slot >= 0 && (strncmp(p, "Kd ", 3) == 0 || strncmp(p, "Kd\t", 3) == 0)) {
            float r = 0.8f, g = 0.8f, b = 0.8f;
            if (sscanf(p + 3, "%f %f %f", &r, &g, &b) == 3) {
                float *md = &g_staged.mat_data[(size_t)cur_slot * 8u];
                md[0] = r; md[1] = g; md[2] = b;
            }
        } else if (cur_slot >= 0 && (strncmp(p, "Ke ", 3) == 0 || strncmp(p, "Ke\t", 3) == 0)) {
            float r = 0, g = 0, b = 0;
            if (sscanf(p + 3, "%f %f %f", &r, &g, &b) == 3) {
                float *md = &g_staged.mat_data[(size_t)cur_slot * 8u];
                md[5] = r; md[6] = g; md[7] = b;
            }
        } else if (cur_slot >= 0 && (strncmp(p, "Ns ", 3) == 0 || strncmp(p, "Ns\t", 3) == 0)) {
            float ns = 32.0f;
            if (sscanf(p + 3, "%f", &ns) == 1) {
                float rough = 1.0f - sqrtf(fmaxf(0.0f, fminf(ns, 1000.0f)) / 1000.0f);
                g_staged.mat_data[(size_t)cur_slot * 8u + 4u] = fmaxf(0.08f, fminf(rough, 1.0f));
            }
        } else if (cur_slot >= 0 && (strncmp(p, "map_Kd ", 7) == 0 || strncmp(p, "map_Kd\t", 7) == 0)) {
            char *t = p + 7;
            while (*t == ' ' || *t == '\t') t++;
            size_t len = strlen(t);
            while (len > 0 && (t[len-1] == '\r' || t[len-1] == '\n' || t[len-1] == ' ' || t[len-1] == '\t')) len--;
            if (len > 0) {
                int32_t ts = load_texture_from_disk(base_dir, std::string(t, len));
                if (ts >= 0) {
                    g_staged.mat_tex[(size_t)cur_slot] = ts;
                    g_staged.tex_count++;
                }
            }
        }
    }
    fclose(f);
}

static int32_t load_obj_file(const std::string &path) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) { g_last_err = "Cannot open OBJ file"; return 0; }

    gv_tex_clear();
    g_staged.mat_data = {0.76f, 0.78f, 0.82f, 0.05f, 0.45f, 0.0f, 0.0f, 0.0f};
    g_staged.mat_tex = {-1};

    std::string base_dir = dir_of(path);
    std::vector<float> vpos, vnorm, vuv;
    std::unordered_map<std::string, uint32_t> mtl_map;
    uint32_t cur_mat = 0;
    bool has_any_norm = false;

    char line[4096];
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\r' || *p == '\n' || *p == '\0') continue;

        if (p[0] == 'v' && (p[1] == ' ' || p[1] == '\t')) {
            float x = 0, y = 0, z = 0;
            if (sscanf(p + 2, "%f %f %f", &x, &y, &z) == 3) {
                vpos.push_back(x); vpos.push_back(y); vpos.push_back(z);
            }
        } else if (p[0] == 'v' && p[1] == 'n' && (p[2] == ' ' || p[2] == '\t')) {
            float x = 0, y = 1, z = 0;
            if (sscanf(p + 3, "%f %f %f", &x, &y, &z) == 3) {
                vnorm.push_back(x); vnorm.push_back(y); vnorm.push_back(z);
                has_any_norm = true;
            }
        } else if (p[0] == 'v' && p[1] == 't' && (p[2] == ' ' || p[2] == '\t')) {
            float u = 0, v = 0;
            if (sscanf(p + 3, "%f %f", &u, &v) >= 2) {
                vuv.push_back(u); vuv.push_back(1.0f - v);
            }
        } else if (strncmp(p, "mtllib ", 7) == 0 || strncmp(p, "mtllib\t", 7) == 0) {
            char *t = p + 7;
            while (*t == ' ' || *t == '\t') t++;
            size_t len = strlen(t);
            while (len > 0 && (t[len-1] == '\r' || t[len-1] == '\n' || t[len-1] == ' ')) len--;
            if (len > 0) parse_mtl_file(base_dir, std::string(t, len), mtl_map);
        } else if (strncmp(p, "usemtl ", 7) == 0 || strncmp(p, "usemtl\t", 7) == 0) {
            char name[512] = {0};
            if (sscanf(p + 7, "%511s", name) == 1) {
                auto it = mtl_map.find(name);
                cur_mat = (it != mtl_map.end()) ? it->second : 0u;
            }
        } else if (p[0] == 'f' && (p[1] == ' ' || p[1] == '\t')) {
            struct FaceV { int vi, ti, ni; };
            std::vector<FaceV> poly;
            char *tok = strtok(p + 2, " \t\r\n");
            while (tok) {
                int vi = 0, ti = 0, ni = 0;
                char *s1 = strchr(tok, '/');
                if (!s1) {
                    vi = atoi(tok);
                } else {
                    vi = atoi(tok);
                    char *s2 = strchr(s1 + 1, '/');
                    if (!s2) {
                        if (s1[1] != '\0') ti = atoi(s1 + 1);
                    } else {
                        if (s2 > s1 + 1) ti = atoi(s1 + 1);
                        if (s2[1] != '\0') ni = atoi(s2 + 1);
                    }
                }
                int nv = (int)(vpos.size() / 3u);
                int nt = (int)(vuv.size() / 2u);
                int nn = (int)(vnorm.size() / 3u);
                if (vi < 0) vi = nv + vi + 1;
                if (ti < 0) ti = nt + ti + 1;
                if (ni < 0) ni = nn + ni + 1;
                if (vi >= 1 && vi <= nv) poly.push_back({vi - 1, ti - 1, ni - 1});
                tok = strtok(nullptr, " \t\r\n");
            }
            if (poly.size() >= 3) {
                // Fan triangulation for triangles, quads, n-gons
                for (size_t k = 1; k + 1 < poly.size(); k++) {
                    const FaceV fv[3] = {poly[0], poly[k], poly[k + 1]};
                    uint32_t base_v = (uint32_t)(g_staged.rest_pos.size() / 3u);
                    for (int c = 0; c < 3; c++) {
                        int vi = fv[c].vi;
                        g_staged.rest_pos.push_back(vpos[vi*3+0]);
                        g_staged.rest_pos.push_back(vpos[vi*3+1]);
                        g_staged.rest_pos.push_back(vpos[vi*3+2]);
                        if (fv[c].ni >= 0 && (size_t)fv[c].ni * 3u + 2u < vnorm.size()) {
                            g_staged.rest_norm.push_back(vnorm[fv[c].ni*3+0]);
                            g_staged.rest_norm.push_back(vnorm[fv[c].ni*3+1]);
                            g_staged.rest_norm.push_back(vnorm[fv[c].ni*3+2]);
                        } else {
                            g_staged.rest_norm.push_back(0.0f);
                            g_staged.rest_norm.push_back(1.0f);
                            g_staged.rest_norm.push_back(0.0f);
                        }
                        if (fv[c].ti >= 0 && (size_t)fv[c].ti * 2u + 1u < vuv.size()) {
                            g_staged.uvs.push_back(vuv[fv[c].ti*2+0]);
                            g_staged.uvs.push_back(vuv[fv[c].ti*2+1]);
                        } else {
                            g_staged.uvs.push_back(0.0f);
                            g_staged.uvs.push_back(0.0f);
                        }
                        g_staged.indices.push_back(base_v + (uint32_t)c);
                    }
                    g_staged.tri_mats.push_back(cur_mat);
                }
            }
        }
    }
    fclose(f);

    if (g_staged.indices.size() < 3) {
        g_last_err = "No triangle faces found in OBJ file";
        return 0;
    }
    if (!has_any_norm) compute_smooth_normals(g_staged);
    g_staged.node_count = 1;
    g_staged.mesh_count = 1;
    g_staged.format_label = "Wavefront OBJ";
    return 1;
}

// ============================================================================
// 3. STL Loader (Binary & ASCII)
// ============================================================================

static int32_t load_stl_file(const std::string &path) {
    std::vector<uint8_t> data;
    if (!read_file_bytes(path, data) || data.size() < 16) {
        g_last_err = "Cannot read STL file";
        return 0;
    }
    gv_tex_clear();
    g_staged.mat_data = {0.72f, 0.78f, 0.85f, 0.15f, 0.38f, 0.0f, 0.0f, 0.0f};
    g_staged.mat_tex = {-1};

    bool is_binary = false;
    uint32_t bin_tris = 0;
    if (data.size() >= 84) {
        memcpy(&bin_tris, data.data() + 80, 4);
        if (84u + (uint64_t)bin_tris * 50u == (uint64_t)data.size() && bin_tris > 0) {
            is_binary = true;
        }
    }

    if (is_binary) {
        g_staged.rest_pos.reserve((size_t)bin_tris * 9u);
        g_staged.rest_norm.reserve((size_t)bin_tris * 9u);
        g_staged.uvs.reserve((size_t)bin_tris * 6u);
        g_staged.indices.reserve((size_t)bin_tris * 3u);
        g_staged.tri_mats.reserve((size_t)bin_tris);
        for (uint32_t t = 0; t < bin_tris; t++) {
            const uint8_t *rec = data.data() + 84u + (size_t)t * 50u;
            float n[3], v[9];
            memcpy(n, rec, 12);
            memcpy(v, rec + 12, 36);
            uint32_t base_v = (uint32_t)(g_staged.rest_pos.size() / 3u);
            for (int k = 0; k < 3; k++) {
                // STL is commonly Z-up; keep original coordinates cleanly
                g_staged.rest_pos.push_back(v[k*3+0]);
                g_staged.rest_pos.push_back(v[k*3+1]);
                g_staged.rest_pos.push_back(v[k*3+2]);
                g_staged.rest_norm.push_back(n[0]);
                g_staged.rest_norm.push_back(n[1]);
                g_staged.rest_norm.push_back(n[2]);
                g_staged.uvs.push_back(0.0f); g_staged.uvs.push_back(0.0f);
                g_staged.indices.push_back(base_v + (uint32_t)k);
            }
            g_staged.tri_mats.push_back(0u);
        }
        g_staged.format_label = "STL (Binary)";
    } else {
        // ASCII STL
        FILE *f = fopen(path.c_str(), "rb");
        if (!f) { g_last_err = "Cannot open ASCII STL"; return 0; }
        char line[1024];
        float cur_n[3] = {0, 1, 0};
        float tri_v[9];
        int vc = 0;
        while (fgets(line, sizeof(line), f)) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (strncmp(p, "facet normal", 12) == 0) {
                sscanf(p + 12, "%f %f %f", &cur_n[0], &cur_n[1], &cur_n[2]);
                vc = 0;
            } else if (strncmp(p, "vertex", 6) == 0 && vc < 3) {
                if (sscanf(p + 6, "%f %f %f", &tri_v[vc*3+0], &tri_v[vc*3+1], &tri_v[vc*3+2]) == 3) {
                    vc++;
                    if (vc == 3) {
                        uint32_t base_v = (uint32_t)(g_staged.rest_pos.size() / 3u);
                        for (int k = 0; k < 3; k++) {
                            g_staged.rest_pos.push_back(tri_v[k*3+0]);
                            g_staged.rest_pos.push_back(tri_v[k*3+1]);
                            g_staged.rest_pos.push_back(tri_v[k*3+2]);
                            g_staged.rest_norm.push_back(cur_n[0]);
                            g_staged.rest_norm.push_back(cur_n[1]);
                            g_staged.rest_norm.push_back(cur_n[2]);
                            g_staged.uvs.push_back(0.0f); g_staged.uvs.push_back(0.0f);
                            g_staged.indices.push_back(base_v + (uint32_t)k);
                        }
                        g_staged.tri_mats.push_back(0u);
                    }
                }
            }
        }
        fclose(f);
        g_staged.format_label = "STL (ASCII)";
    }

    if (g_staged.indices.size() < 3) {
        g_last_err = "No triangles found in STL file";
        return 0;
    }
    compute_smooth_normals(g_staged);
    g_staged.node_count = 1;
    g_staged.mesh_count = 1;
    return 1;
}

// ============================================================================
// 4. Stanford PLY Loader (ASCII & Binary Little-Endian)
// ============================================================================

static size_t ply_type_bytes(const std::string &t) {
    if (t == "char" || t == "uchar" || t == "int8" || t == "uint8") return 1;
    if (t == "short" || t == "ushort" || t == "int16" || t == "uint16") return 2;
    if (t == "int" || t == "uint" || t == "float" || t == "int32" || t == "uint32" || t == "float32") return 4;
    if (t == "double" || t == "float64") return 8;
    return 4;
}

static float ply_read_val(const uint8_t *p, const std::string &t) {
    if (t == "float" || t == "float32") { float v; memcpy(&v, p, 4); return v; }
    if (t == "double" || t == "float64") { double v; memcpy(&v, p, 8); return (float)v; }
    if (t == "uchar" || t == "uint8") return (float)p[0];
    if (t == "char" || t == "int8") return (float)(int8_t)p[0];
    if (t == "ushort" || t == "uint16") { uint16_t v; memcpy(&v, p, 2); return (float)v; }
    if (t == "short" || t == "int16") { int16_t v; memcpy(&v, p, 2); return (float)v; }
    if (t == "uint" || t == "uint32") { uint32_t v; memcpy(&v, p, 4); return (float)v; }
    if (t == "int" || t == "int32") { int32_t v; memcpy(&v, p, 4); return (float)v; }
    return 0.0f;
}

static int32_t load_ply_file(const std::string &path) {
    std::vector<uint8_t> data;
    if (!read_file_bytes(path, data) || data.size() < 16) {
        g_last_err = "Cannot read PLY file";
        return 0;
    }
    gv_tex_clear();
    g_staged.mat_data = {0.75f, 0.78f, 0.82f, 0.08f, 0.45f, 0.0f, 0.0f, 0.0f};
    g_staged.mat_tex = {-1};

    struct Prop { std::string type; std::string name; };
    bool is_ascii = false, is_bin_le = false;
    size_t num_verts = 0, num_faces = 0;
    std::vector<Prop> vprops;
    std::string face_cnt_type = "uchar", face_idx_type = "int";
    int section = 0; // 1 = vertex, 2 = face

    size_t pos = 0;
    while (pos < data.size()) {
        size_t eol = pos;
        while (eol < data.size() && data[eol] != '\n') eol++;
        std::string line((const char *)data.data() + pos, eol - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        pos = (eol < data.size()) ? (eol + 1) : data.size();

        if (line == "end_header") break;
        if (line.rfind("format ascii", 0) == 0) is_ascii = true;
        else if (line.rfind("format binary_little_endian", 0) == 0) is_bin_le = true;
        else if (line.rfind("element vertex ", 0) == 0) { num_verts = (size_t)strtoull(line.c_str() + 15, nullptr, 10); section = 1; }
        else if (line.rfind("element face ", 0) == 0) { num_faces = (size_t)strtoull(line.c_str() + 13, nullptr, 10); section = 2; }
        else if (line.rfind("element ", 0) == 0) { section = 0; }
        else if (line.rfind("property ", 0) == 0) {
            if (section == 1) {
                char t[64] = {0}, n[64] = {0};
                if (sscanf(line.c_str() + 9, "%63s %63s", t, n) == 2) vprops.push_back({t, n});
            } else if (section == 2 && line.rfind("property list ", 0) == 0) {
                char ct[64] = {0}, it[64] = {0};
                if (sscanf(line.c_str() + 14, "%63s %63s", ct, it) == 2) {
                    face_cnt_type = ct; face_idx_type = it;
                }
            }
        }
    }

    if ((!is_ascii && !is_bin_le) || num_verts == 0 || num_faces == 0) {
        g_last_err = "Unsupported or empty PLY file (requires ASCII or binary_little_endian with faces)";
        return 0;
    }

    int ix_x = -1, ix_y = -1, ix_z = -1, ix_nx = -1, ix_ny = -1, ix_nz = -1;
    for (int i = 0; i < (int)vprops.size(); i++) {
        if (vprops[i].name == "x") ix_x = i;
        else if (vprops[i].name == "y") ix_y = i;
        else if (vprops[i].name == "z") ix_z = i;
        else if (vprops[i].name == "nx") ix_nx = i;
        else if (vprops[i].name == "ny") ix_ny = i;
        else if (vprops[i].name == "nz") ix_nz = i;
    }
    if (ix_x < 0 || ix_y < 0 || ix_z < 0) { g_last_err = "PLY missing x/y/z vertex properties"; return 0; }

    bool has_norm = (ix_nx >= 0 && ix_ny >= 0 && ix_nz >= 0);
    g_staged.rest_pos.resize(num_verts * 3u, 0.0f);
    g_staged.rest_norm.resize(num_verts * 3u, 0.0f);
    g_staged.uvs.resize(num_verts * 2u, 0.0f);

    if (is_ascii) {
        const char *cur = (const char *)data.data() + pos;
        const char *end = (const char *)data.data() + data.size();
        for (size_t v = 0; v < num_verts && cur < end; v++) {
            for (int p = 0; p < (int)vprops.size() && cur < end; p++) {
                char *next = nullptr;
                float val = strtof(cur, &next);
                cur = (next && next > cur) ? next : (cur + 1);
                if (p == ix_x) g_staged.rest_pos[v*3+0] = val;
                else if (p == ix_y) g_staged.rest_pos[v*3+1] = val;
                else if (p == ix_z) g_staged.rest_pos[v*3+2] = val;
                else if (p == ix_nx) g_staged.rest_norm[v*3+0] = val;
                else if (p == ix_ny) g_staged.rest_norm[v*3+1] = val;
                else if (p == ix_nz) g_staged.rest_norm[v*3+2] = val;
            }
        }
        std::vector<uint32_t> poly;
        for (size_t fi = 0; fi < num_faces && cur < end; fi++) {
            char *next = nullptr;
            long n = strtol(cur, &next, 10);
            cur = (next && next > cur) ? next : (cur + 1);
            if (n < 3 || n > 64) continue;
            poly.clear();
            for (long k = 0; k < n && cur < end; k++) {
                long idx = strtol(cur, &next, 10);
                cur = (next && next > cur) ? next : (cur + 1);
                if (idx >= 0 && (size_t)idx < num_verts) poly.push_back((uint32_t)idx);
            }
            for (size_t k = 1; k + 1 < poly.size(); k++) {
                g_staged.indices.push_back(poly[0]);
                g_staged.indices.push_back(poly[k]);
                g_staged.indices.push_back(poly[k + 1]);
                g_staged.tri_mats.push_back(0u);
            }
        }
        g_staged.format_label = "PLY (ASCII)";
    } else {
        for (size_t v = 0; v < num_verts && pos < data.size(); v++) {
            for (int p = 0; p < (int)vprops.size(); p++) {
                size_t sz = ply_type_bytes(vprops[p].type);
                if (pos + sz > data.size()) break;
                float val = ply_read_val(data.data() + pos, vprops[p].type);
                pos += sz;
                if (p == ix_x) g_staged.rest_pos[v*3+0] = val;
                else if (p == ix_y) g_staged.rest_pos[v*3+1] = val;
                else if (p == ix_z) g_staged.rest_pos[v*3+2] = val;
                else if (p == ix_nx) g_staged.rest_norm[v*3+0] = val;
                else if (p == ix_ny) g_staged.rest_norm[v*3+1] = val;
                else if (p == ix_nz) g_staged.rest_norm[v*3+2] = val;
            }
        }
        size_t csz = ply_type_bytes(face_cnt_type);
        size_t isz = ply_type_bytes(face_idx_type);
        std::vector<uint32_t> poly;
        for (size_t fi = 0; fi < num_faces && pos + csz <= data.size(); fi++) {
            int n = (int)ply_read_val(data.data() + pos, face_cnt_type);
            pos += csz;
            if (n < 3 || n > 64 || pos + (size_t)n * isz > data.size()) break;
            poly.clear();
            for (int k = 0; k < n; k++) {
                uint32_t idx = (uint32_t)ply_read_val(data.data() + pos, face_idx_type);
                pos += isz;
                if (idx < num_verts) poly.push_back(idx);
            }
            for (size_t k = 1; k + 1 < poly.size(); k++) {
                g_staged.indices.push_back(poly[0]);
                g_staged.indices.push_back(poly[k]);
                g_staged.indices.push_back(poly[k + 1]);
                g_staged.tri_mats.push_back(0u);
            }
        }
        g_staged.format_label = "PLY (Binary)";
    }

    if (g_staged.indices.size() < 3) { g_last_err = "No valid faces found in PLY file"; return 0; }
    if (!has_norm) compute_smooth_normals(g_staged);
    g_staged.node_count = 1;
    g_staged.mesh_count = 1;
    return 1;
}

// ============================================================================
// Exported C ABI for Blood (`NativeWin`)
// ============================================================================

extern "C" {

void gv_extra_free(void) {
    clear_staged();
}

int32_t gv_extra_last_error(uint8_t *out, size_t cap) {
    if (!out || cap == 0 || g_last_err.empty()) return 0;
    size_t n = std::min(cap, g_last_err.size());
    memcpy(out, g_last_err.data(), n);
    return (int32_t)n;
}

int32_t gv_extra_format_label(uint8_t *out, size_t cap) {
    if (!out || cap == 0 || g_staged.format_label.empty()) return 0;
    size_t n = std::min(cap, g_staged.format_label.size());
    memcpy(out, g_staged.format_label.data(), n);
    return (int32_t)n;
}

int32_t gv_extra_load(const uint8_t *path_utf8, size_t path_len, uint32_t *counts, size_t counts_len) {
    clear_staged();
    if (!path_utf8 || path_len == 0 || !counts || counts_len < 10) return 0;
    std::string path((const char *)path_utf8, path_len);
    std::string ext = lower_ext(path);

    int32_t ok = 0;
    if (ext == ".fbx") ok = load_fbx_file(path);
    else if (ext == ".obj") ok = load_obj_file(path);
    else if (ext == ".stl") ok = load_stl_file(path);
    else if (ext == ".ply") ok = load_ply_file(path);
    else {
        g_last_err = "Unsupported 3D file extension: " + ext;
        return 0;
    }
    if (!ok) return 0;

    counts[0] = (uint32_t)(g_staged.rest_pos.size() / 3u);
    counts[1] = (uint32_t)g_staged.indices.size();
    counts[2] = (uint32_t)g_staged.tri_mats.size();
    counts[3] = g_staged.mat_count;
    counts[4] = g_staged.tex_count;
    counts[5] = g_staged.node_count;
    counts[6] = g_staged.mesh_count;
    counts[7] = g_staged.joint_count;
    counts[8] = g_fbx ? (uint32_t)g_fbx->anim_stacks.count : 0u;
    counts[9] = g_staged.flags;
    return 1;
}

void gv_extra_read(
    float *pos, size_t pos_len,
    float *norm, size_t norm_len,
    float *uv, size_t uv_len,
    uint32_t *idx, size_t idx_len,
    uint32_t *tri_mats, size_t tm_len,
    float *mat_data, size_t md_len,
    int32_t *mat_tex, size_t mt_len,
    uint16_t *joints, size_t j_len,
    float *weights, size_t w_len,
    uint32_t *vnode, size_t vn_len,
    int32_t *vskin, size_t vs_len
) {
    if (pos && pos_len >= g_staged.rest_pos.size() && !g_staged.rest_pos.empty())
        memcpy(pos, g_staged.rest_pos.data(), g_staged.rest_pos.size() * sizeof(float));
    if (norm && norm_len >= g_staged.rest_norm.size() && !g_staged.rest_norm.empty())
        memcpy(norm, g_staged.rest_norm.data(), g_staged.rest_norm.size() * sizeof(float));
    if (uv && uv_len >= g_staged.uvs.size() && !g_staged.uvs.empty())
        memcpy(uv, g_staged.uvs.data(), g_staged.uvs.size() * sizeof(float));
    if (idx && idx_len >= g_staged.indices.size() && !g_staged.indices.empty())
        memcpy(idx, g_staged.indices.data(), g_staged.indices.size() * sizeof(uint32_t));
    if (tri_mats && tm_len >= g_staged.tri_mats.size() && !g_staged.tri_mats.empty())
        memcpy(tri_mats, g_staged.tri_mats.data(), g_staged.tri_mats.size() * sizeof(uint32_t));
    if (mat_data && md_len >= g_staged.mat_data.size() && !g_staged.mat_data.empty())
        memcpy(mat_data, g_staged.mat_data.data(), g_staged.mat_data.size() * sizeof(float));
    if (mat_tex && mt_len >= g_staged.mat_tex.size() && !g_staged.mat_tex.empty())
        memcpy(mat_tex, g_staged.mat_tex.data(), g_staged.mat_tex.size() * sizeof(int32_t));
    if (joints && j_len >= g_staged.joints.size() && !g_staged.joints.empty())
        memcpy(joints, g_staged.joints.data(), g_staged.joints.size() * sizeof(uint16_t));
    if (weights && w_len >= g_staged.weights.size() && !g_staged.weights.empty())
        memcpy(weights, g_staged.weights.data(), g_staged.weights.size() * sizeof(float));
    if (vnode && vn_len >= g_staged.vert_node.size() && !g_staged.vert_node.empty())
        memcpy(vnode, g_staged.vert_node.data(), g_staged.vert_node.size() * sizeof(uint32_t));
    if (vskin && vs_len >= g_staged.vert_skin_base.size() && !g_staged.vert_skin_base.empty())
        memcpy(vskin, g_staged.vert_skin_base.data(), g_staged.vert_skin_base.size() * sizeof(int32_t));

    // Release temporary CPU vectors (keep g_fbx + g_fbx_skins alive for real-time FBX animation!)
    g_staged.rest_pos.clear(); g_staged.rest_pos.shrink_to_fit();
    g_staged.rest_norm.clear(); g_staged.rest_norm.shrink_to_fit();
    g_staged.uvs.clear(); g_staged.uvs.shrink_to_fit();
    g_staged.indices.clear(); g_staged.indices.shrink_to_fit();
    g_staged.tri_mats.clear(); g_staged.tri_mats.shrink_to_fit();
    g_staged.mat_data.clear(); g_staged.mat_data.shrink_to_fit();
    g_staged.mat_tex.clear(); g_staged.mat_tex.shrink_to_fit();
    g_staged.joints.clear(); g_staged.joints.shrink_to_fit();
    g_staged.weights.clear(); g_staged.weights.shrink_to_fit();
    g_staged.vert_node.clear(); g_staged.vert_node.shrink_to_fit();
    g_staged.vert_skin_base.clear(); g_staged.vert_skin_base.shrink_to_fit();
}

int32_t gv_fbx_anim_info(uint64_t clip_idx, uint8_t *name_out, size_t name_cap, float *out_duration) {
    if (!g_fbx || clip_idx >= g_fbx->anim_stacks.count) return 0;
    const ufbx_anim_stack *st = g_fbx->anim_stacks.data[clip_idx];
    double dur = st->time_end - st->time_begin;
    if (dur < 0.0) dur = 0.0;
    if (out_duration) *out_duration = (float)dur;
    std::string nm = (st->name.length > 0) ? std::string(st->name.data, st->name.length) : ("Clip " + std::to_string(clip_idx + 1));
    size_t n = std::min(name_cap, nm.size());
    if (name_out && n > 0) memcpy(name_out, nm.data(), n);
    return (int32_t)n;
}

int32_t gv_fbx_eval_pose(
    uint64_t clip_idx,
    float time_s,
    const float *rest_pos, size_t pos_len,
    const float *rest_norm, size_t norm_len,
    const uint16_t *joints, size_t joints_len,
    const float *weights, size_t weights_len,
    const uint32_t *vert_node, size_t vn_len,
    const int32_t *vert_skin_base, size_t vs_len,
    float *out_pos, size_t out_pos_len,
    float *out_norm, size_t out_norm_len
) {
    if (!g_fbx) return 0;

    ufbx_scene *eval = nullptr;
    const ufbx_scene *src = g_fbx;
    if (clip_idx < g_fbx->anim_stacks.count) {
        const ufbx_anim_stack *st = g_fbx->anim_stacks.data[clip_idx];
        double dur = st->time_end - st->time_begin;
        double eval_t = st->time_begin;
        if (dur > 1e-5) {
            eval_t = st->time_begin + fmod((double)time_s, dur);
        }
        ufbx_evaluate_opts eopts = {0};
        eval = ufbx_evaluate_scene(g_fbx, st->anim, eval_t, &eopts, nullptr);
        if (eval) src = eval;
    }

    size_t n_nodes = src->nodes.count;
    g_fbx_node_mats.resize(n_nodes * 16u);
    for (size_t i = 0; i < n_nodes; i++) {
        ufbx_mat_to_col16(src->nodes.data[i]->geometry_to_world, &g_fbx_node_mats[i * 16u]);
    }

    g_fbx_joint_mats.resize((size_t)g_staged.joint_count * 16u);
    for (const FbxSkinRef &ref : g_fbx_skins) {
        if (ref.mesh_idx >= src->meshes.count) continue;
        const ufbx_mesh *mesh = src->meshes.data[ref.mesh_idx];
        if (ref.deformer_idx >= mesh->skin_deformers.count) continue;
        const ufbx_skin_deformer *sd = mesh->skin_deformers.data[ref.deformer_idx];
        for (uint32_t j = 0; j < ref.joint_count && j < sd->clusters.count; j++) {
            const ufbx_skin_cluster *cl = sd->clusters.data[j];
            ufbx_matrix m = ufbx_identity_matrix;
            if (cl && cl->bone_node) {
                m = ufbx_matrix_mul(&cl->bone_node->node_to_world, &cl->geometry_to_bone);
            }
            ufbx_mat_to_col16(m, &g_fbx_joint_mats[((size_t)ref.joint_base + (size_t)j) * 16u]);
        }
    }

    gv_skin_vertices(
        rest_pos, pos_len, rest_norm, norm_len,
        joints, joints_len, weights, weights_len,
        vert_node, vn_len, vert_skin_base, vs_len,
        g_fbx_node_mats.data(), g_fbx_node_mats.size(),
        g_fbx_joint_mats.data(), g_fbx_joint_mats.size(),
        out_pos, out_pos_len, out_norm, out_norm_len
    );

    if (eval) ufbx_free_scene(eval);
    return 1;
}

const ufbx_scene *gv_extra_get_fbx_scene(void) {
    return g_fbx;
}

size_t gv_extra_get_fbx_skin_count(void) {
    return g_fbx_skins.size();
}

int32_t gv_extra_get_fbx_skin_info(size_t idx, uint32_t *mesh_idx, uint32_t *def_idx, int32_t *joint_base, uint32_t *joint_count) {
    if (idx >= g_fbx_skins.size()) return 0;
    const FbxSkinRef &r = g_fbx_skins[idx];
    if (mesh_idx) *mesh_idx = r.mesh_idx;
    if (def_idx) *def_idx = r.deformer_idx;
    if (joint_base) *joint_base = r.joint_base;
    if (joint_count) *joint_count = r.joint_count;
    return 1;
}

} // extern "C"
