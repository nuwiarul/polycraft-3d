#!/usr/bin/env bash
# Builds all native C/C++ static libraries for PolyCraft 3D on Linux or macOS:
#   libdraco.a, libdraco_shim.a, libcodecs.a, libwebpdecoder.a, libformats.a
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

UNAME_S="$(uname -s)"
case "$UNAME_S" in
    Darwin) OS_DIR="macos"; JOBS="$(sysctl -n hw.ncpu)" ;;
    Linux)  OS_DIR="linux"; JOBS="$(nproc)" ;;
    *)      echo "Unsupported OS: $UNAME_S" >&2; exit 1 ;;
esac

OUT_DIR="$ROOT_DIR/vendor/lib/$OS_DIR"
mkdir -p "$OUT_DIR"

FORCE=0
if [[ "${1:-}" == "--force" ]]; then FORCE=1; fi

if [[ "$FORCE" -eq 0 ]] && \
   [[ -f "$OUT_DIR/libdraco.a" ]] && \
   [[ -f "$OUT_DIR/libdraco_shim.a" ]] && \
   [[ -f "$OUT_DIR/libcodecs.a" ]] && \
   [[ -f "$OUT_DIR/libwebpdecoder.a" ]] && \
   [[ -f "$OUT_DIR/libformats.a" ]]; then
    echo "All vendor static libraries already present in $OUT_DIR (pass --force to rebuild)."
    exit 0
fi

CC="${CC:-clang}"
CXX="${CXX:-clang++}"
AR="${AR:-ar}"

WORK="${TMPDIR:-/tmp}/polycraft-vendor-$OS_DIR"
OBJ="$WORK/obj"
mkdir -p "$WORK" "$OBJ"

echo "==> Building PolyCraft 3D native static libraries for $OS_DIR ($JOBS jobs)"
echo "    CC=$CC  CXX=$CXX  OUT=$OUT_DIR"

# 1. Google Draco (decoder + encoder)
if [[ ! -d "$WORK/draco" ]]; then
    git clone --depth 1 --filter=blob:none --sparse https://github.com/google/draco.git "$WORK/draco"
    git -C "$WORK/draco" sparse-checkout set cmake src
fi
cmake -S "$WORK/draco" -B "$WORK/draco-build" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$CC" \
    -DCMAKE_CXX_COMPILER="$CXX" \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DBUILD_SHARED_LIBS=OFF \
    -DDRACO_TESTS=OFF
cmake --build "$WORK/draco-build" --target draco_static -j "$JOBS"
DRACO_LIB="$(find "$WORK/draco-build" -name 'libdraco.a' -type f | head -n 1)"
if [[ -z "$DRACO_LIB" ]]; then
    cmake --build "$WORK/draco-build" -j "$JOBS"
    DRACO_LIB="$(find "$WORK/draco-build" -name 'libdraco.a' -type f | head -n 1)"
fi
cp "$DRACO_LIB" "$OUT_DIR/libdraco.a"

"$CXX" -c -O2 -DNDEBUG -fPIC -std=c++17 \
    -I"$WORK/draco/src" -I"$WORK/draco-build" \
    "$ROOT_DIR/vendor/draco_shim.cpp" -o "$OBJ/draco_shim.o"
rm -f "$OUT_DIR/libdraco_shim.a"
"$AR" rcs "$OUT_DIR/libdraco_shim.a" "$OBJ/draco_shim.o"

# 2. Meshoptimizer (vertex/index codecs + LOD simplifier + vertex welding)
if [[ ! -d "$WORK/meshopt" ]]; then
    git clone --depth 1 https://github.com/zeux/meshoptimizer.git "$WORK/meshopt"
fi
for f in vertexcodec indexcodec vertexfilter simplifier indexgenerator vfetchoptimizer; do
    "$CXX" -c -O2 -DNDEBUG -fPIC -std=c++17 -I"$WORK/meshopt/src" \
        "$WORK/meshopt/src/${f}.cpp" -o "$OBJ/${f}.o"
done

# 3. Basis Universal (KTX2 ETC1S + UASTC + Zstd)
if [[ ! -d "$WORK/basisu" ]]; then
    git clone --depth 1 --filter=blob:none --sparse https://github.com/BinomialLLC/basis_universal.git "$WORK/basisu"
    git -C "$WORK/basisu" sparse-checkout set transcoder zstd
fi
"$CC" -c -O2 -DNDEBUG -fPIC "$WORK/basisu/zstd/zstddeclib.c" -o "$OBJ/zstddeclib.o"
"$CXX" -c -O2 -DNDEBUG -fPIC -std=c++17 \
    -DBASISD_SUPPORT_KTX2=1 -DBASISD_SUPPORT_KTX2_ZSTD=1 \
    -I"$WORK/basisu/transcoder" -I"$WORK/basisu/zstd" \
    "$WORK/basisu/transcoder/basisu_transcoder.cpp" -o "$OBJ/basisu_transcoder.o"

# 4. libwebp (static decoder)
if [[ ! -d "$WORK/libwebp" ]]; then
    git clone --depth 1 --filter=blob:none --sparse https://github.com/webmproject/libwebp.git "$WORK/libwebp"
    git -C "$WORK/libwebp" sparse-checkout set src cmake sharpyuv
fi
cmake -S "$WORK/libwebp" -B "$WORK/libwebp-build" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$CC" \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DBUILD_SHARED_LIBS=OFF \
    -DWEBP_BUILD_ANIM_UTILS=OFF \
    -DWEBP_BUILD_CWEBP=OFF \
    -DWEBP_BUILD_DWEBP=OFF \
    -DWEBP_BUILD_GIF2WEBP=OFF \
    -DWEBP_BUILD_IMG2WEBP=OFF \
    -DWEBP_BUILD_VWEBP=OFF \
    -DWEBP_BUILD_WEBPINFO=OFF \
    -DWEBP_BUILD_LIBWEBPMUX=OFF \
    -DWEBP_BUILD_WEBPMUX=OFF \
    -DWEBP_BUILD_EXTRAS=OFF
cmake --build "$WORK/libwebp-build" --target webpdecoder -j "$JOBS"
WEBP_LIB="$(find "$WORK/libwebp-build" -name 'libwebpdecoder.a' -type f | head -n 1)"
cp "$WEBP_LIB" "$OUT_DIR/libwebpdecoder.a"

# Archive codecs_shim + meshopt codecs + basisu + zstd -> libcodecs.a
"$CXX" -c -O2 -DNDEBUG -fPIC -std=c++17 \
    -I"$WORK/meshopt/src" -I"$WORK/basisu/transcoder" -I"$WORK/libwebp/src" \
    "$ROOT_DIR/vendor/codecs_shim.cpp" -o "$OBJ/codecs_shim.o"
rm -f "$OUT_DIR/libcodecs.a"
"$AR" rcs "$OUT_DIR/libcodecs.a" \
    "$OBJ/codecs_shim.o" "$OBJ/vertexcodec.o" "$OBJ/indexcodec.o" "$OBJ/vertexfilter.o" \
    "$OBJ/basisu_transcoder.o" "$OBJ/zstddeclib.o"

# 5. ufbx + extra_formats + exporter + mesh_detail -> libformats.a
mkdir -p "$WORK/ufbx"
if [[ ! -f "$WORK/ufbx/ufbx.h" ]]; then
    curl -fsSL https://raw.githubusercontent.com/ufbx/ufbx/master/ufbx.h -o "$WORK/ufbx/ufbx.h"
    curl -fsSL https://raw.githubusercontent.com/ufbx/ufbx/master/ufbx.c -o "$WORK/ufbx/ufbx.c"
fi
"$CC" -c -O2 -DNDEBUG -fPIC "$WORK/ufbx/ufbx.c" -o "$OBJ/ufbx.o"
"$CXX" -c -O2 -DNDEBUG -fPIC -std=c++17 -I"$WORK/ufbx" \
    "$ROOT_DIR/vendor/extra_formats.cpp" -o "$OBJ/extra_formats.o"
"$CXX" -c -O2 -DNDEBUG -fPIC -std=c++17 -I"$WORK/ufbx" \
    "$ROOT_DIR/vendor/exporter.cpp" -o "$OBJ/exporter.o"
"$CXX" -c -O2 -DNDEBUG -fPIC -std=c++17 -I"$WORK/meshopt/src" \
    "$ROOT_DIR/vendor/mesh_detail.cpp" -o "$OBJ/mesh_detail.o"

rm -f "$OUT_DIR/libformats.a"
"$AR" rcs "$OUT_DIR/libformats.a" \
    "$OBJ/ufbx.o" "$OBJ/extra_formats.o" "$OBJ/exporter.o" \
    "$OBJ/simplifier.o" "$OBJ/indexgenerator.o" "$OBJ/vfetchoptimizer.o" "$OBJ/mesh_detail.o"

echo "==> Done! Built static libraries in $OUT_DIR:"
ls -lh "$OUT_DIR"/*.a
