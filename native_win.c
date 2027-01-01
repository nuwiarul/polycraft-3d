// Windows OS integration for PolyCraft 3D:
//  - File Explorer Drag-and-Drop (DragAcceptFiles + WM_DROPFILES subclass)
//  - Runtime Window Title Bar / Taskbar Icon (WM_SETICON)
//  - Native Win32 Open, Save, Multi-Select Open, and Folder Picker Dialogs

#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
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

static const UINT_PTR GV_SUBCLASS_ID = 0x50433344u;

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
    if (out != NULL && n > 0) memcpy(out, g_drop_path, (size_t)n);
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
    ofn.lpstrTitle = L"PolyCraft 3D — Open 3D Model";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;

    if (!GetOpenFileNameW(&ofn)) return 0;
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
    const wchar_t *title = L"PolyCraft 3D — Export 3D Model";
    switch (fmt_idx) {
        case 0: filter = L"glTF Binary (*.glb)\0*.glb\0All Files (*.*)\0*.*\0"; def_ext = L"glb"; break;
        case 1: filter = L"glTF JSON (*.gltf)\0*.gltf\0All Files (*.*)\0*.*\0"; def_ext = L"gltf"; break;
        case 2: filter = L"Wavefront OBJ (*.obj)\0*.obj\0All Files (*.*)\0*.*\0"; def_ext = L"obj"; break;
        case 3: filter = L"STL Binary (*.stl)\0*.stl\0All Files (*.*)\0*.*\0"; def_ext = L"stl"; break;
        case 4: filter = L"Stanford PLY (*.ply)\0*.ply\0All Files (*.*)\0*.*\0"; def_ext = L"ply"; break;
        case 5: filter = L"Gzip GLB (*.glb.gz)\0*.glb.gz\0All Files (*.*)\0*.*\0"; def_ext = L"gz"; break;
        default: break;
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
    ofn.lpstrTitle = L"PolyCraft 3D — Select Files for Batch Convert";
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
        int u8 = WideCharToMultiByte(CP_UTF8, 0, first, -1, NULL, 0, NULL, NULL);
        if (u8 > 1 && (size_t)(u8 - 1) <= cap) {
            WideCharToMultiByte(CP_UTF8, 0, first, -1, (char *)out, (int)cap, NULL, NULL);
            pos = (size_t)(u8 - 1);
        }
    } else {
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
    bi.lpszTitle = L"PolyCraft 3D — Pilih Folder Output";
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
