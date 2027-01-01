// Native Win32 helpers for Blood GLB/glTF Viewer:
//  1. Windows File Explorer Drag-and-Drop (DragAcceptFiles + WM_DROPFILES subclass)
//  2. Windows Native Open File Dialog (GetOpenFileNameW)
//  3. Windows WIC in-memory PNG/JPEG/BMP/WebP texture decoder (zero external image deps)
//  4. High-speed Z-buffered 3D triangle rasterizer with perspective-correct UV texturing,
//     PBR studio lighting, wireframe, normals visualization, and ground grid

#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <wincodec.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "app_icon_data.h"

#ifndef WM_COPYGLOBALDATA
#define WM_COPYGLOBALDATA 0x0049
#endif

static HWND g_hwnd = NULL;
static int g_hook_installed = 0;
static HICON g_icon_big = NULL;
static HICON g_icon_small = NULL;
static char g_drop_path[4096];
static int32_t g_drop_len = 0;
static int g_drop_pending = 0;

static const UINT_PTR GV_SUBCLASS_ID = 0x474C4256u;

static BOOL CALLBACK gv_find_window_cb(HWND hwnd, LPARAM lparam) {
    (void)lparam;
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != NULL) return TRUE;
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_CHILD) != 0) return TRUE;
    g_hwnd = hwnd;
    return FALSE;
}

static LRESULT CALLBACK gv_subclass_proc(
    HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
    UINT_PTR subclass_id, DWORD_PTR ref_data
) {
    (void)ref_data;
    if (msg == WM_DROPFILES) {
        HDROP hdrop = (HDROP)wparam;
        wchar_t wpath[4096];
        UINT n = DragQueryFileW(hdrop, 0, wpath, (UINT)(sizeof(wpath) / sizeof(wpath[0])));
        if (n > 0) {
            int utf8_len = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, g_drop_path, (int)sizeof(g_drop_path), NULL, NULL);
            if (utf8_len > 1) {
                g_drop_len = (int32_t)(utf8_len - 1);
                g_drop_pending = 1;
            }
        }
        DragFinish(hdrop);
        SetForegroundWindow(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, gv_subclass_proc, subclass_id);
        if (g_hwnd == hwnd) {
            g_hwnd = NULL;
            g_hook_installed = 0;
        }
    }
    return DefSubclassProc(hwnd, msg, wparam, lparam);
}

int32_t gv_install_drop_hook(void) {
    if (g_hook_installed && g_hwnd != NULL && IsWindow(g_hwnd)) return 1;
    g_hwnd = NULL;
    EnumThreadWindows(GetCurrentThreadId(), gv_find_window_cb, 0);
    if (g_hwnd == NULL) return 0;

    DragAcceptFiles(g_hwnd, TRUE);
    ChangeWindowMessageFilterEx(g_hwnd, WM_DROPFILES, MSGFLT_ALLOW, NULL);
    ChangeWindowMessageFilterEx(g_hwnd, WM_COPYDATA, MSGFLT_ALLOW, NULL);
    ChangeWindowMessageFilterEx(g_hwnd, WM_COPYGLOBALDATA, MSGFLT_ALLOW, NULL);

    // Apply embedded custom app icon to window title bar, Taskbar, and Alt+Tab
    if (!g_icon_big) {
        g_icon_big = CreateIconFromResourceEx(
            (PBYTE)GV_ICON_48_PNG, (DWORD)sizeof(GV_ICON_48_PNG),
            TRUE, 0x00030000, 48, 48, LR_DEFAULTCOLOR
        );
    }
    if (!g_icon_small) {
        g_icon_small = CreateIconFromResourceEx(
            (PBYTE)GV_ICON_16_PNG, (DWORD)sizeof(GV_ICON_16_PNG),
            TRUE, 0x00030000, 16, 16, LR_DEFAULTCOLOR
        );
    }
    if (g_icon_big) {
        SendMessageW(g_hwnd, WM_SETICON, ICON_BIG, (LPARAM)g_icon_big);
        SetClassLongPtrW(g_hwnd, GCLP_HICON, (LONG_PTR)g_icon_big);
    }
    if (g_icon_small) {
        SendMessageW(g_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)g_icon_small);
        SetClassLongPtrW(g_hwnd, GCLP_HICONSM, (LONG_PTR)g_icon_small);
    }

    if (SetWindowSubclass(g_hwnd, gv_subclass_proc, GV_SUBCLASS_ID, 0)) {
        g_hook_installed = 1;
        return 1;
    }
    return 0;
}

int32_t gv_poll_dropped_file(uint8_t *out, size_t cap) {
    if (!g_hook_installed) gv_install_drop_hook();
    if (!g_drop_pending || g_drop_len <= 0) return 0;
    int32_t n = g_drop_len;
    if ((size_t)n > cap) n = (int32_t)cap;
    if (out != NULL && n > 0) {
        memcpy(out, g_drop_path, (size_t)n);
    }
    g_drop_pending = 0;
    g_drop_len = 0;
    return n;
}

int32_t gv_open_file_dialog(uint8_t *out, size_t cap) {
    if (!g_hook_installed) gv_install_drop_hook();
    wchar_t wfile[4096];
    wfile[0] = L'\0';

    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter =
        L"All Supported 3D Models (*.glb;*.gltf;*.fbx;*.obj;*.stl;*.ply;*.glb.gz)\0*.glb;*.gltf;*.fbx;*.obj;*.stl;*.ply;*.glb.gz;*.gltf.gz\0"
        L"glTF / GLB Models (*.glb;*.gltf;*.glb.gz)\0*.glb;*.gltf;*.glb.gz;*.gltf.gz\0"
        L"Autodesk FBX Models (*.fbx)\0*.fbx\0"
        L"Wavefront OBJ Models (*.obj)\0*.obj\0"
        L"STL 3D Print Models (*.stl)\0*.stl\0"
        L"Stanford PLY Models (*.ply)\0*.ply\0"
        L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile = wfile;
    ofn.nMaxFile = (DWORD)(sizeof(wfile) / sizeof(wfile[0]));
    ofn.lpstrTitle = L"Open 3D Model (.glb / .gltf / .fbx / .obj / .stl / .ply)";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;

    if (!GetOpenFileNameW(&ofn)) {
        return 0;
    }
    int utf8_len = WideCharToMultiByte(CP_UTF8, 0, wfile, -1, NULL, 0, NULL, NULL);
    if (utf8_len <= 1) return 0;
    char tmp[4096];
    if (utf8_len > (int)sizeof(tmp)) return 0;
    WideCharToMultiByte(CP_UTF8, 0, wfile, -1, tmp, (int)sizeof(tmp), NULL, NULL);
    int32_t n = (int32_t)(utf8_len - 1);
    if ((size_t)n > cap) n = (int32_t)cap;
    if (out != NULL && n > 0) {
        memcpy(out, tmp, (size_t)n);
    }
    return n;
}

int32_t gv_save_file_dialog(
    const uint8_t *default_name, size_t name_len,
    int32_t fmt_idx,
    uint8_t *out, size_t cap
) {
    if (!g_hook_installed) gv_install_drop_hook();
    wchar_t wfile[4096];
    wfile[0] = L'\0';
    if (default_name && name_len > 0) {
        char tmp_in[1024];
        size_t copy_n = name_len < (sizeof(tmp_in) - 1) ? name_len : (sizeof(tmp_in) - 1);
        memcpy(tmp_in, default_name, copy_n);
        tmp_in[copy_n] = '\0';
        MultiByteToWideChar(CP_UTF8, 0, tmp_in, -1, wfile, (int)(sizeof(wfile) / sizeof(wfile[0])));
    }

    const wchar_t *filter = L"GLB Binary (*.glb)\0*.glb\0All Files (*.*)\0*.*\0";
    const wchar_t *def_ext = L"glb";
    const wchar_t *title = L"Export 3D Model";
    switch (fmt_idx) {
        case 0:
            filter = L"glTF Binary (*.glb)\0*.glb\0All Files (*.*)\0*.*\0";
            def_ext = L"glb";
            title = L"Export as GLB (.glb)";
            break;
        case 1:
            filter = L"glTF JSON (*.gltf)\0*.gltf\0All Files (*.*)\0*.*\0";
            def_ext = L"gltf";
            title = L"Export as glTF (.gltf)";
            break;
        case 2:
            filter = L"Wavefront OBJ (*.obj)\0*.obj\0All Files (*.*)\0*.*\0";
            def_ext = L"obj";
            title = L"Export as Wavefront OBJ (.obj + .mtl)";
            break;
        case 3:
            filter = L"STL Binary (*.stl)\0*.stl\0All Files (*.*)\0*.*\0";
            def_ext = L"stl";
            title = L"Export as STL (.stl)";
            break;
        case 4:
            filter = L"Stanford PLY (*.ply)\0*.ply\0All Files (*.*)\0*.*\0";
            def_ext = L"ply";
            title = L"Export as PLY (.ply)";
            break;
        case 5:
            filter = L"Gzip GLB (*.glb.gz)\0*.glb.gz\0All Files (*.*)\0*.*\0";
            def_ext = L"gz";
            title = L"Export as Gzip GLB (.glb.gz)";
            break;
        default:
            break;
    }

    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = wfile;
    ofn.nMaxFile = (DWORD)(sizeof(wfile) / sizeof(wfile[0]));
    ofn.lpstrDefExt = def_ext;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;

    if (!GetSaveFileNameW(&ofn)) return 0;

    int utf8_len = WideCharToMultiByte(CP_UTF8, 0, wfile, -1, NULL, 0, NULL, NULL);
    if (utf8_len <= 1) return 0;
    char tmp[4096];
    if (utf8_len > (int)sizeof(tmp)) return 0;
    WideCharToMultiByte(CP_UTF8, 0, wfile, -1, tmp, (int)sizeof(tmp), NULL, NULL);
    int32_t n = (int32_t)(utf8_len - 1);
    if ((size_t)n > cap) n = (int32_t)cap;
    if (out != NULL && n > 0) memcpy(out, tmp, (size_t)n);
    return n;
}

int32_t gv_open_multi_files_dialog(uint8_t *out, size_t cap) {
    if (!g_hook_installed) gv_install_drop_hook();
    const DWORD WBUF_LEN = 32768;
    wchar_t *wbuf = (wchar_t *)calloc(WBUF_LEN, sizeof(wchar_t));
    if (!wbuf) return 0;

    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter =
        L"All Supported 3D Models (*.glb;*.gltf;*.fbx;*.obj;*.stl;*.ply;*.glb.gz)\0*.glb;*.gltf;*.fbx;*.obj;*.stl;*.ply;*.glb.gz;*.gltf.gz\0"
        L"Autodesk FBX Models (*.fbx)\0*.fbx\0"
        L"glTF / GLB Models (*.glb;*.gltf)\0*.glb;*.gltf\0"
        L"OBJ / STL / PLY (*.obj;*.stl;*.ply)\0*.obj;*.stl;*.ply\0"
        L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile = wbuf;
    ofn.nMaxFile = WBUF_LEN;
    ofn.lpstrTitle = L"Select 3D Model Files for Batch Convert (Ctrl/Shift to multi-select)";
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;

    if (!GetOpenFileNameW(&ofn)) {
        free(wbuf);
        return 0;
    }

    size_t pos = 0;
    wchar_t *first = wbuf;
    size_t first_len = wcslen(first);
    wchar_t *next = first + first_len + 1;

    if (*next == L'\0') {
        // Single file selected
        int u8 = WideCharToMultiByte(CP_UTF8, 0, first, -1, NULL, 0, NULL, NULL);
        if (u8 > 1 && (size_t)(u8 - 1) <= cap) {
            WideCharToMultiByte(CP_UTF8, 0, first, -1, (char *)out, (int)cap, NULL, NULL);
            pos = (size_t)(u8 - 1);
        }
    } else {
        // Multiple files: first = directory, subsequent = filenames
        wchar_t full[4096];
        char u8tmp[4096];
        while (*next != L'\0') {
            size_t fn_len = wcslen(next);
            if (first_len + fn_len + 2 < 4096) {
                memcpy(full, first, first_len * sizeof(wchar_t));
                size_t k = first_len;
                if (k > 0 && full[k - 1] != L'\\' && full[k - 1] != L'/') full[k++] = L'\\';
                memcpy(full + k, next, (fn_len + 1) * sizeof(wchar_t));
                int u8 = WideCharToMultiByte(CP_UTF8, 0, full, -1, u8tmp, (int)sizeof(u8tmp), NULL, NULL);
                if (u8 > 1) {
                    size_t slen = (size_t)(u8 - 1);
                    if (pos > 0 && pos + 1 < cap) out[pos++] = '\n';
                    if (pos + slen <= cap) {
                        memcpy(out + pos, u8tmp, slen);
                        pos += slen;
                    }
                }
            }
            next += fn_len + 1;
        }
    }
    free(wbuf);
    return (int32_t)pos;
}

int32_t gv_pick_folder_dialog(uint8_t *out, size_t cap) {
    if (!g_hook_installed) gv_install_drop_hook();
    HRESULT hr_co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int did_co = SUCCEEDED(hr_co);

    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = g_hwnd;
    bi.lpszTitle = L"Pilih Folder Output untuk Hasil Batch Convert";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;

    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    int32_t n = 0;
    if (pidl) {
        wchar_t wpath[4096];
        if (SHGetPathFromIDListW(pidl, wpath)) {
            int utf8_len = WideCharToMultiByte(CP_UTF8, 0, wpath, -1, NULL, 0, NULL, NULL);
            if (utf8_len > 1) {
                char tmp[4096];
                if (utf8_len <= (int)sizeof(tmp)) {
                    WideCharToMultiByte(CP_UTF8, 0, wpath, -1, tmp, (int)sizeof(tmp), NULL, NULL);
                    n = (int32_t)(utf8_len - 1);
                    if ((size_t)n > cap) n = (int32_t)cap;
                    if (out != NULL && n > 0) memcpy(out, tmp, (size_t)n);
                }
            }
        }
        CoTaskMemFree(pidl);
    }
    if (did_co) CoUninitialize();
    return n;
}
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
        if (krgba && kw > 0 && kh > 0) {
            return gv_tex_store_new(kw, kh, krgba);
        }
        return -1;
    }

    // 2. WebP (EXT_texture_webp via static libwebpdecoder)
    if (len >= 12 &&
        data[0] == 'R' && data[1] == 'I' && data[2] == 'F' && data[3] == 'F' &&
        data[8] == 'W' && data[9] == 'E' && data[10] == 'B' && data[11] == 'P') {
        uint32_t ww = 0, wh = 0;
        uint8_t *wrgba = gv_webp_decode_rgba(data, len, &ww, &wh);
        if (wrgba && ww > 0 && wh > 0) {
            return gv_tex_store_new(ww, wh, wrgba);
        }
        return -1;
    }

    // 3. PNG / JPEG / BMP / GIF / TIFF via Windows WIC

    HRESULT hr_co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int did_co = SUCCEEDED(hr_co);

    IWICImagingFactory *factory = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *conv = NULL;
    IStream *stream = NULL;
    HGLOBAL hmem = NULL;
    int32_t result = -1;

    HRESULT hr = CoCreateInstance(
        &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
        &IID_IWICImagingFactory, (void **)&factory
    );
    if (FAILED(hr) || !factory) goto cleanup;

    hmem = GlobalAlloc(GMEM_MOVEABLE, len);
    if (!hmem) goto cleanup;
    void *locked = GlobalLock(hmem);
    if (!locked) goto cleanup;
    memcpy(locked, data, len);
    GlobalUnlock(hmem);

    hr = CreateStreamOnHGlobal(hmem, TRUE, &stream);
    if (FAILED(hr) || !stream) goto cleanup;
    hmem = NULL; // owned by stream now

    hr = IWICImagingFactory_CreateDecoderFromStream(
        factory, stream, NULL, WICDecodeMetadataCacheOnLoad, &decoder
    );
    if (FAILED(hr) || !decoder) goto cleanup;

    hr = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    if (FAILED(hr) || !frame) goto cleanup;

    UINT w = 0, h = 0;
    hr = IWICBitmapFrameDecode_GetSize(frame, &w, &h);
    if (FAILED(hr) || w == 0 || h == 0 || w > 8192 || h > 8192) goto cleanup;

    hr = IWICImagingFactory_CreateFormatConverter(factory, &conv);
    if (FAILED(hr) || !conv) goto cleanup;

    hr = IWICFormatConverter_Initialize(
        conv, (IWICBitmapSource *)frame,
        &GUID_WICPixelFormat32bppRGBA,
        WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom
    );
    if (FAILED(hr)) goto cleanup;

    size_t stride = (size_t)w * 4u;
    size_t bytes = stride * (size_t)h;
    uint8_t *rgba = (uint8_t *)malloc(bytes);
    if (!rgba) goto cleanup;

    hr = IWICFormatConverter_CopyPixels(conv, NULL, (UINT)stride, (UINT)bytes, rgba);
    if (FAILED(hr)) {
        free(rgba);
        goto cleanup;
    }

    result = gv_tex_store_new((uint32_t)w, (uint32_t)h, rgba);

cleanup:
    if (conv) IWICFormatConverter_Release(conv);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (stream) IStream_Release(stream);
    if (hmem) GlobalFree(hmem);
    if (factory) IWICImagingFactory_Release(factory);
    if (did_co) CoUninitialize();
    return result;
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

static uint8_t *gv_resize_rgba_wic_or_bilinear(
    const uint8_t *src, uint32_t sw, uint32_t sh,
    uint32_t dw, uint32_t dh
) {
    size_t dst_stride = (size_t)dw * 4u;
    size_t dst_bytes = dst_stride * (size_t)dh;
    uint8_t *dst = (uint8_t *)malloc(dst_bytes);
    if (!dst) return NULL;

    // 1. Try Windows WIC high-quality scaler (Fant for downscale, HighQualityCubic for upscale)
    HRESULT hr_co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int did_co = SUCCEEDED(hr_co);
    IWICImagingFactory *factory = NULL;
    IWICBitmap *src_bmp = NULL;
    IWICBitmapScaler *scaler = NULL;
    int wic_ok = 0;

    HRESULT hr = CoCreateInstance(
        &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
        &IID_IWICImagingFactory, (void **)&factory
    );
    if (SUCCEEDED(hr) && factory) {
        hr = IWICImagingFactory_CreateBitmapFromMemory(
            factory, sw, sh, &GUID_WICPixelFormat32bppRGBA,
            sw * 4u, (UINT)((size_t)sw * (size_t)sh * 4u), (BYTE *)src, &src_bmp
        );
        if (SUCCEEDED(hr) && src_bmp) {
            hr = IWICImagingFactory_CreateBitmapScaler(factory, &scaler);
            if (SUCCEEDED(hr) && scaler) {
                WICBitmapInterpolationMode mode = (dw <= sw && dh <= sh)
                    ? WICBitmapInterpolationModeFant
                    : WICBitmapInterpolationModeHighQualityCubic;
                hr = IWICBitmapScaler_Initialize(scaler, (IWICBitmapSource *)src_bmp, dw, dh, mode);
                if (FAILED(hr)) {
                    hr = IWICBitmapScaler_Initialize(scaler, (IWICBitmapSource *)src_bmp, dw, dh, WICBitmapInterpolationModeCubic);
                }
                if (SUCCEEDED(hr)) {
                    hr = IWICBitmapScaler_CopyPixels(scaler, NULL, (UINT)dst_stride, (UINT)dst_bytes, dst);
                    if (SUCCEEDED(hr)) wic_ok = 1;
                }
            }
        }
    }
    if (scaler) IWICBitmapScaler_Release(scaler);
    if (src_bmp) IWICBitmap_Release(src_bmp);
    if (factory) IWICImagingFactory_Release(factory);
    if (did_co) CoUninitialize();
    if (wic_ok) return dst;

    // 2. Fallback clean bilinear scaler
    for (uint32_t y = 0; y < dh; y++) {
        float fy = ((float)y + 0.5f) * ((float)sh / (float)dh) - 0.5f;
        if (fy < 0.0f) fy = 0.0f;
        if (fy > (float)(sh - 1)) fy = (float)(sh - 1);
        uint32_t y0 = (uint32_t)fy;
        uint32_t y1 = (y0 + 1 < sh) ? (y0 + 1) : y0;
        float wy = fy - (float)y0;
        for (uint32_t x = 0; x < dw; x++) {
            float fx = ((float)x + 0.5f) * ((float)sw / (float)dw) - 0.5f;
            if (fx < 0.0f) fx = 0.0f;
            if (fx > (float)(sw - 1)) fx = (float)(sw - 1);
            uint32_t x0 = (uint32_t)fx;
            uint32_t x1 = (x0 + 1 < sw) ? (x0 + 1) : x0;
            float wx = fx - (float)x0;
            const uint8_t *p00 = src + ((size_t)y0 * sw + x0) * 4u;
            const uint8_t *p10 = src + ((size_t)y0 * sw + x1) * 4u;
            const uint8_t *p01 = src + ((size_t)y1 * sw + x0) * 4u;
            const uint8_t *p11 = src + ((size_t)y1 * sw + x1) * 4u;
            uint8_t *o = dst + ((size_t)y * dw + x) * 4u;
            for (int c = 0; c < 4; c++) {
                float top = (float)p00[c] * (1.0f - wx) + (float)p10[c] * wx;
                float bot = (float)p01[c] * (1.0f - wx) + (float)p11[c] * wx;
                int val = (int)(top * (1.0f - wy) + bot * wy + 0.5f);
                o[c] = (uint8_t)(val < 0 ? 0 : (val > 255 ? 255 : val));
            }
        }
    }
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

    uint8_t *resized = gv_resize_rgba_wic_or_bilinear(tex->orig_rgba, tex->orig_w, tex->orig_h, nw, nh);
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

int32_t gv_tex_encode_png(int32_t slot, uint8_t **out_buf, size_t *out_len) {
    if (out_buf) *out_buf = NULL;
    if (out_len) *out_len = 0;
    if (slot < 0 || slot >= g_tex_count) return 0;
    const GvTexture *tex = &g_textures[slot];
    if (!tex->rgba || tex->w == 0 || tex->h == 0) return 0;

    HRESULT hr_co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int did_co = SUCCEEDED(hr_co);

    IWICImagingFactory *factory = NULL;
    IWICBitmapEncoder *encoder = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    IStream *stream = NULL;
    uint8_t *bgra = NULL;
    int32_t ok = 0;

    HRESULT hr = CoCreateInstance(
        &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
        &IID_IWICImagingFactory, (void **)&factory
    );
    if (FAILED(hr) || !factory) goto done;

    hr = CreateStreamOnHGlobal(NULL, TRUE, &stream);
    if (FAILED(hr) || !stream) goto done;

    hr = IWICImagingFactory_CreateEncoder(factory, &GUID_ContainerFormatPng, NULL, &encoder);
    if (FAILED(hr) || !encoder) goto done;

    hr = IWICBitmapEncoder_Initialize(encoder, stream, WICBitmapEncoderNoCache);
    if (FAILED(hr)) goto done;

    hr = IWICBitmapEncoder_CreateNewFrame(encoder, &frame, NULL);
    if (FAILED(hr) || !frame) goto done;

    hr = IWICBitmapFrameEncode_Initialize(frame, NULL);
    if (FAILED(hr)) goto done;

    hr = IWICBitmapFrameEncode_SetSize(frame, tex->w, tex->h);
    if (FAILED(hr)) goto done;

    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    hr = IWICBitmapFrameEncode_SetPixelFormat(frame, &pf);
    if (FAILED(hr)) goto done;

    size_t npix = (size_t)tex->w * (size_t)tex->h;
    size_t nbytes = npix * 4u;
    bgra = (uint8_t *)malloc(nbytes);
    if (!bgra) goto done;
    for (size_t i = 0; i < npix; i++) {
        bgra[i * 4u + 0u] = tex->rgba[i * 4u + 2u];
        bgra[i * 4u + 1u] = tex->rgba[i * 4u + 1u];
        bgra[i * 4u + 2u] = tex->rgba[i * 4u + 0u];
        bgra[i * 4u + 3u] = tex->rgba[i * 4u + 3u];
    }

    hr = IWICBitmapFrameEncode_WritePixels(frame, tex->h, tex->w * 4u, (UINT)nbytes, bgra);
    if (FAILED(hr)) goto done;

    hr = IWICBitmapFrameEncode_Commit(frame);
    if (FAILED(hr)) goto done;
    hr = IWICBitmapEncoder_Commit(encoder);
    if (FAILED(hr)) goto done;

    STATSTG stg;
    ZeroMemory(&stg, sizeof(stg));
    hr = IStream_Stat(stream, &stg, STATFLAG_NONAME);
    if (FAILED(hr) || stg.cbSize.QuadPart == 0) goto done;

    HGLOBAL hmem = NULL;
    hr = GetHGlobalFromStream(stream, &hmem);
    if (FAILED(hr) || !hmem) goto done;

    size_t png_sz = (size_t)stg.cbSize.QuadPart;
    void *locked = GlobalLock(hmem);
    if (!locked) goto done;
    uint8_t *copy = (uint8_t *)malloc(png_sz);
    if (copy) {
        memcpy(copy, locked, png_sz);
        if (out_buf) *out_buf = copy;
        if (out_len) *out_len = png_sz;
        ok = 1;
    }
    GlobalUnlock(hmem);

done:
    if (bgra) free(bgra);
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (encoder) IWICBitmapEncoder_Release(encoder);
    if (stream) IStream_Release(stream);
    if (factory) IWICImagingFactory_Release(factory);
    if (did_co) CoUninitialize();
    return ok;
}

// ============================================================================
// High-speed Z-buffered 3D software renderer (textured PBR + grid + modes)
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

    // 1. Studio dark vertical gradient + clear Z-buffer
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

    // 2. Ground grid at Y = 0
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

        // Material lookup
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

        // Lighting factors shared across triangle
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

uint64_t gv_time_ms(void) {
    return (uint64_t)GetTickCount64();
}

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
                // Identity fallback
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

        // Normal transform via upper 3x3 cofactor matrix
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

