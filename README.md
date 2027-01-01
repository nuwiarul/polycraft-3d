<p align="center">
  <img src="assets/app_icon.png" width="128" height="128" alt="PolyCraft 3D Icon" />
</p>

# PolyCraft 3D

**PolyCraft 3D** adalah aplikasi desktop native lintas-platform (**Windows, macOS, dan Linux**) untuk **3D Model Viewer, Multi-Format Converter, LOD / Smooth Detail Optimizer, dan Texture Resizer**, dibangun menggunakan bahasa pemrograman **[Blood](https://blood-lang.org)** dan **Native UI (`pkg/ui`: Direct3D 12 di Windows, Metal/AppKit di macOS, Wayland/X11/Vulkan di Linux)**.

---

## Fitur Utama

- **Multi-Format 3D Viewer** (Open File Dialog, Drag-and-Drop, & CLI argument):
  - **glTF 2.0 / GLB** (`.glb`, `.gltf`, `.glb.gz`, `.gltf.gz`) dengan seluruh ekstensi kompresi: `KHR_draco_mesh_compression`, `EXT_meshopt_compression`, `KHR_mesh_quantization`, `EXT_mesh_gpu_instancing`, `KHR_texture_basisu` (KTX2 ETC1S/UASTC + Zstd), `EXT_texture_webp`, PNG/JPEG/BMP/TGA, dan Gzip.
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
  - Menampilkan dimensi seluruh tekstur dalam model (`width × height`) dengan resize **Global** maupun **Per-Tekstur** (`Orig`, `2048`, `1024`, `512`, `256`, `128`, `50%`, mode *Downscale Cap* atau *Exact/Upscale*) menggunakan filter Mitchell-Netravali 2-pass yang identik di Windows, macOS, dan Linux.

---

## Kompatibilitas Platform

| Platform | Backend UI | File Dialog & OS Integration | Format Paket |
|---|---|---|---|
| **Windows (x64)** | Win32 + Direct3D 12 + DirectWrite | `native_win.c` (Win32 Dialogs, `WM_DROPFILES`, PE `.ico` + `WM_SETICON`) | Standalone `PolyCraft3D.exe` |
| **macOS (arm64 / x64)** | AppKit + Metal + CoreText | `native_macos.m` (`NSOpenPanel`, `NSSavePanel`, Finder Drag-and-Drop, Dock Icon) | `PolyCraft 3D.app`, `.dmg`, `.tar.gz` |
| **Linux (x86_64 / arm64)** | Wayland/X11 + Vulkan/wgpu + HarfBuzz | `native_linux.c` (`zenity` / `kdialog` native dialogs, FreeDesktop `.desktop` + icon) | `PolyCraft3D-linux-<arch>.tar.gz` (+ `install.sh`) |

---

## Cara Build & Packaging

### 1. Windows (x64)

**Prasyarat:**
- **Blood `0.0.28+`** (`blood.exe` di `PATH` atau `%LOCALAPPDATA%\Programs\Blood\bin\blood.exe`)
- **Visual Studio 2022** / Build Tools (C++ workload + Windows SDK)
- *(Static library `vendor/lib/windows/*.lib` sudah tersedia siap pakai di repo.)*

**Build & Packaging:**
```powershell
# Build + embed icon ke dist\PolyCraft3D.exe
.\build.ps1

# Build + jalankan seluruh automated test
.\build.ps1 -RunTests

# Build ke path kustom
.\build.ps1 -Out "F:\release\PolyCraft3D.exe"
```

---

### 2. macOS (Apple Silicon / Intel)

**Prasyarat:**
- **Xcode Command Line Tools** (`xcode-select --install`)
- **CMake** (`brew install cmake`)
- **Blood `0.0.28+`** ([unduh rilis macOS](https://github.com/anomalyco/blood/releases))

**Build & Packaging (`.app` + `.icns` + `.dmg` + `.tar.gz`):**
```bash
chmod +x scripts/*.sh

# Otomatis membangun vendor/lib/macos/*.a (Draco, Meshopt, BasisU, WebP, ufbx),
# menjalankan test, membungkus PolyCraft 3D.app + AppIcon.icns + ad-hoc codesign,
# serta membuat dist/PolyCraft3D-macos-<arch>.dmg & .tar.gz
./scripts/package_macos.sh --test
```

Untuk build ulang library native saja:
```bash
./scripts/build_vendor.sh --force
```

---

### 3. Linux (Ubuntu / Debian / Fedora / Arch)

**Prasyarat (contoh Ubuntu/Debian):**
```bash
sudo apt-get update
sudo apt-get install -y clang cmake ninja-build pkg-config curl git \
  libwayland-dev libxkbcommon-dev libxcb1-dev libxcb-randr0-dev \
  libharfbuzz-dev libfontconfig1-dev libfreetype-dev libdbus-1-dev \
  zenity
```
*(Untuk KDE, `kdialog` juga didukung otomatis sebagai fallback `zenity`.)*
- Pasang **Blood `0.0.28+`** ([unduh rilis Linux](https://github.com/anomalyco/blood/releases)).

**Build & Packaging (binary + `.desktop` + icon + `install.sh` + `.tar.gz`):**
```bash
chmod +x scripts/*.sh

# Otomatis membangun vendor/lib/linux/*.a, menjalankan test, dan membuat paket .tar.gz
./scripts/package_linux.sh --test
```

**Instalasi hasil paket di Linux:**
```bash
tar -xzf dist/PolyCraft3D-linux-x86_64.tar.gz
cd PolyCraft3D-linux-x86_64
./install.sh
```

---

### 4. Build Otomatis Multi-Platform via GitHub Actions

Repository ini dilengkapi workflow [`.github/workflows/build.yml`](.github/workflows/build.yml) yang otomatis mem-build, menguji (`blood check` + `blood test`), dan mem-package **Windows `.exe`**, **Linux `.tar.gz`**, dan **macOS `.dmg`/`.tar.gz`** di setiap push ke `main` maupun pembuatan tag rilis (`git tag v1.1.0 && git push --tags`).

---

## Struktur Proyek

```text
polycraft_3d/
├── package.blood             # Manifest Blood multi-platform (common/windows/macos/linux)
├── main.blood                # Entry point, Native UI (pkg/ui), & event loop
├── gltf.blood                # Loader glTF 2.0/GLB + skinning & animasi evaluator
├── converter.blood           # Converter, Batch Convert, LOD/Smooth, & Texture Resizer
├── polycraft_3d_tests.blood  # Automated test suite
├── native_core.c             # Core C portabel: 3D rasterizer, skinning, texture bank (stb)
├── native_win.c              # Adapter OS Windows (Win32 dialogs, WM_DROPFILES, WM_SETICON)
├── native_macos.m            # Adapter OS macOS (AppKit NSOpenPanel/NSSavePanel, Drag-Drop)
├── native_linux.c            # Adapter OS Linux (zenity/kdialog dialogs via fork/execvp)
├── app_icon_data.h           # Byte array icon PNG untuk runtime window/dock icon
├── build.ps1                 # Skrip build & packaging Windows
├── make_and_embed_icon.ps1   # Generator .ico + PE resource icon stamper
├── scripts/
│   ├── build_vendor.sh       # Builder static libs (Draco, Meshopt, BasisU, WebP, ufbx) Linux/macOS
│   ├── package_linux.sh      # Builder & packager Linux (.tar.gz + .desktop + install.sh)
│   └── package_macos.sh      # Builder & packager macOS (.app + .icns + .dmg + .tar.gz)
├── assets/
│   ├── app_icon.png          # Icon 512x512 transparan
│   └── app_icon.ico          # Multi-size Windows ICO (16..256 px)
├── vendor/
│   ├── stb/                  # stb_image.h & stb_image_write.h (public domain)
│   ├── draco_shim.cpp        # Wrapper C ABI Google Draco (decode & encode)
│   ├── codecs_shim.cpp       # Wrapper meshoptimizer + BasisU KTX2 + libwebp
│   ├── extra_formats.cpp     # Loader FBX (ufbx), OBJ+MTL, STL, PLY
│   ├── exporter.cpp          # Exporter GLB, glTF, OBJ+MTL+PNG, STL, PLY
│   ├── mesh_detail.cpp       # LOD Simplifier (meshoptimizer) & PN-Triangles Smooth Subdivide
│   └── lib/windows/          # Prebuilt static libraries Windows x64 (.lib)
└── .github/workflows/
    └── build.yml             # Multi-platform CI & Release workflow (Win/macOS/Linux)
```
