<p align="center">
  <img src="assets/app_icon.png" width="128" height="128" alt="PolyCraft 3D Icon" />
</p>

# PolyCraft 3D

**PolyCraft 3D** adalah aplikasi desktop native Windows untuk **3D Model Viewer, Multi-Format Converter, LOD / Smooth Detail Optimizer, dan Texture Resizer**, dibangun menggunakan bahasa pemrograman **[Blood](https://blood-lang.org)** dan **Native UI (`pkg/ui`: Win32 + Direct3D 12 + DirectComposition + DirectWrite)** dalam **1 file `.exe` standalone tanpa DLL eksternal**.

---

## Fitur Utama

- **Multi-Format 3D Viewer** (Open File Dialog, Drag-and-Drop dari File Explorer, dan CLI argument):
  - **glTF 2.0 / GLB** (`.glb`, `.gltf`, `.glb.gz`, `.gltf.gz`) lengkap dengan semua ekstensi kompresi: `KHR_draco_mesh_compression`, `EXT_meshopt_compression`, `KHR_mesh_quantization`, `EXT_mesh_gpu_instancing`, `KHR_texture_basisu` (KTX2 ETC1S/UASTC + Zstd), `EXT_texture_webp`, PNG/JPEG/BMP, dan Gzip.
  - **Autodesk FBX** (`.fbx`, Binary & ASCII via `ufbx`), konversi otomatis ke Y-up & meter, tekstur embedded/eksternal, skeletal skinning, dan animasi.
  - **Wavefront OBJ** (`.obj` + `.mtl` + tekstur), **STL** (Binary & ASCII), dan **Stanford PLY** (ASCII & Binary Little-Endian).
- **Skeletal Skinning & Multi-Clip Animation:**
  - Pemutaran animasi real-time untuk glTF/GLB & FBX, lengkap dengan ComboBox pemilih clip, Play/Pause (`P`), dan Restart.
- **3D Converter & Batch Convert:**
  - Export ke **`.glb`**, **`.gltf`** (self-contained base64), **`.glb.gz`**, **`.obj` (+ `.mtl` + `.png`)**, **`.stl`** (Binary), dan **`.ply`** (Binary).
  - Mendukung **FBX Animated → GLB Animated** (baking 30 FPS), opsi **Draco Compression**, **`Rig+Anim` vs `Bake Pose`**, **Scale Multiplier** (`0.01x` – `100x`), **Ground & Center (`Y = 0`)**, dan **Batch Convert** banyak file sekaligus.
- **Mesh Detail / LOD (Non-Destruktif):**
  - **LOD Simplification** (`75%`, `50%`, `25%`, `10%`) via `meshoptimizer` yang menjaga UV, normal, batas material, serta skinning & animasi.
  - **Smooth Subdivision** (`Smooth 4x`, `Smooth 9x`) via Curved PN-Triangles dengan toggle **Keep Sharp Edges (45°)** dan batas aman otomatis (`650k tris`).
  - **1-Click Export LOD Pack** (`_LOD0`, `_LOD1`, `_LOD2`).
- **Texture Inspector & Non-Destructive Resizer:**
  - Menampilkan dimensi seluruh tekstur dalam model (`width × height`) dengan resize **Global** maupun **Per-Tekstur** (`Orig`, `2048`, `1024`, `512`, `256`, `128`, `50%`, mode *Downscale Cap* atau *Exact/Upscale*) menggunakan Windows WIC Fant/HighQualityCubic.

---

## Prasyarat Build (Windows x64)

1. **Windows 10 / 11 (x64)**
2. **Blood Compiler (`0.0.28+`)** — `blood.exe` tersedia di `PATH` atau `%LOCALAPPDATA%\Programs\Blood\bin\blood.exe`.
3. **Visual Studio 2022** (atau *Build Tools for Visual Studio 2022*) dengan workload **Desktop development with C++** (menyediakan `clang`, MSVC, dan Windows 10/11 SDK).

> Library C/C++ statis Windows x64 (`draco.lib`, `draco_shim.lib`, `codecs.lib`, `webpdecoder.lib`, `formats.lib`) sudah tersedia siap pakai di folder `vendor/lib/` sehingga Anda tidak perlu meng-compile ulang library pihak ketiga saat build biasa.

---

## Cara Build & Packaging

### 1. Build Cepat (1 Perintah — Direkomendasikan)

Buka PowerShell di dalam folder `polycraft_3d`, lalu jalankan:

```powershell
.\build.ps1
```

Skrip ini otomatis menjalankan:
1. `blood check` (validasi tipe & ownership)
2. `blood build polycraft_3d.main -o dist\PolyCraft3D.exe`
3. Menanamkan multi-size icon (`assets\app_icon.ico`) ke PE Resource `.exe` agar tampil di Windows Explorer, Taskbar, dan Alt+Tab.

Opsi tambahan:
```powershell
# Build + jalankan semua automated test terlebih dahulu
.\build.ps1 -RunTests

# Build ke lokasi output kustom
.\build.ps1 -Out "F:\release\PolyCraft3D.exe"
```

### 2. Build Manual (Langkah demi Langkah)

```powershell
# 1. Validasi kode
blood check

# 2. Jalankan automated test
blood test

# 3. Compile standalone executable
blood build polycraft_3d.main -o dist\PolyCraft3D.exe

# 4. Tanamkan icon Windows (.ico) ke PE resource executable
powershell -ExecutionPolicy Bypass -File .\make_and_embed_icon.ps1 -EmbedIntoExe .\dist\PolyCraft3D.exe
```

### 3. Mengganti Icon Aplikasi (Opsional)

Jika ingin mengganti gambar icon (mis. dari file PNG/JPG 1:1):

```powershell
powershell -ExecutionPolicy Bypass -File .\make_and_embed_icon.ps1 -SourceImage .\my_new_icon.png
.\build.ps1
```

Perintah tersebut akan otomatis memperbarui `assets/app_icon.png`, `assets/app_icon.ico` (7 ukuran: 16–256 px), dan `app_icon_data.h` (icon runtime title bar).

---

## Struktur Proyek

```text
polycraft_3d/
├── package.blood             # Manifest paket Blood & konfigurasi link FFI
├── package.lock              # Lockfile dependensi Blood
├── main.blood                # Entry point, Native UI (pkg/ui), & event loop
├── gltf.blood                # Loader glTF 2.0/GLB + skinning & animasi evaluator
├── converter.blood           # Pipeline Converter, Batch Convert, LOD, & Texture Resize
├── polycraft_3d_tests.blood  # Automated tests
├── native_win.c              # Win32 dialogs, drag-and-drop, WIC image codec, 3D rasterizer
├── app_icon_data.h           # Byte array icon PNG (16px & 48px) untuk WM_SETICON
├── build.ps1                 # Skrip build & packaging 1-perintah
├── make_and_embed_icon.ps1   # Generator .ico + PE resource icon stamper
├── assets/
│   ├── app_icon.png          # Icon 512x512 transparan
│   └── app_icon.ico          # Multi-size Windows ICO (16..256 px)
└── vendor/
    ├── draco_shim.cpp        # Wrapper C ABI Google Draco (decode & encode)
    ├── codecs_shim.cpp       # Wrapper meshoptimizer + BasisU KTX2 + libwebp
    ├── extra_formats.cpp     # Loader FBX (ufbx), OBJ+MTL, STL, PLY
    ├── exporter.cpp          # Exporter GLB, glTF, OBJ+MTL+PNG, STL, PLY
    ├── mesh_detail.cpp       # LOD Simplifier (meshoptimizer) & PN-Triangles Smooth Subdivide
    └── lib/                  # Static libraries Windows x64 (.lib)
```

---

## Rebuild Native Static Libraries (`vendor/lib/*.lib`) dari Source

Jika Anda memodifikasi file di `vendor/*.cpp`, kompilasi ulang dengan **x64 Native Tools Command Prompt for VS 2022** (MSVC `/O2 /MD /DNDEBUG /EHsc /std:c++17`):

- **`draco.lib` + `draco_shim.lib`**: dibangun dari [google/draco](https://github.com/google/draco) (CMake Release, `/MD`) + `vendor/draco_shim.cpp`.
- **`codecs.lib`**: dibangun dari [meshoptimizer](https://github.com/zeux/meshoptimizer) (`vertexcodec.cpp`, `indexcodec.cpp`, `vertexfilter.cpp`) + [basis_universal](https://github.com/BinomialLLC/basis_universal) (`basisu_transcoder.cpp` + `zstddeclib.c`) + `vendor/codecs_shim.cpp`.
- **`webpdecoder.lib`**: dibangun dari [libwebp](https://chromium.googlesource.com/webm/libwebp) (`WEBP_BUILD_LIBWEBPMUX=OFF`).
- **`formats.lib`**: dibangun dari [ufbx](https://github.com/ufbx/ufbx) (`ufbx.c`) + `meshoptimizer` (`simplifier.cpp`, `indexgenerator.cpp`, `vfetchoptimizer.cpp`) + `vendor/extra_formats.cpp` + `vendor/exporter.cpp` + `vendor/mesh_detail.cpp`.

---

## Kompatibilitas Platform (Windows / macOS / Linux)

| Platform | Status Saat Ini | Keterangan |
|---|---|---|
| **Windows (x64)** | **Didukung Penuh** | Standalone `.exe` dengan Win32 + Direct3D 12 + DirectWrite + WIC. |
| **macOS** | **Belum langsung jalan** | Membutuhkan adapter OS (`native_macos.m` untuk `NSOpenPanel`/`NSSavePanel` + drag-and-drop), pengganti Windows WIC (mis. `stb_image` / ImageIO), dan kompilasi ulang `vendor/lib/*.a` untuk `arm64`/`x86_64` + blok `macos:` di `package.blood`. |
| **Linux** | **Belum langsung jalan** | Membutuhkan adapter OS (`native_linux.c` untuk `xdg-desktop-portal`/`zenity`), pengganti Windows WIC (mis. `stb_image` + `stb_image_write` + `stb_image_resize2`), dan kompilasi ulang `vendor/lib/*.a` + blok `linux:` di `package.blood`. |

> Catatan: **Blood `pkg/ui`** sendiri sudah mendukung Windows (D3D12), macOS (Metal/AppKit), dan Linux (Vulkan/Wayland), dan seluruh kode Blood (`main.blood`, `gltf.blood`, `converter.blood`) serta C++ (`ufbx`, `draco`, `meshoptimizer`, `basisu`, `libwebp`, software 3D rasterizer) bersifat portabel. Hanya lapisan OS kecil di `native_win.c` dan biner `vendor/lib/*.lib` yang perlu dibuatkan padanan macOS/Linux.
