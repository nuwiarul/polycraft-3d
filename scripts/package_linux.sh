#!/usr/bin/env bash
# Builds and packages PolyCraft 3D for Linux (standalone binary + desktop entry + icon + .tar.gz)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$ROOT_DIR"

RUN_TESTS=0
if [[ "${1:-}" == "--test" ]]; then RUN_TESTS=1; fi

BLOOD="${BLOOD:-$(command -v blood || true)}"
if [[ -z "$BLOOD" ]]; then
    echo "Error: blood CLI not found in PATH." >&2
    exit 1
fi

ARCH="$(uname -m)"
if [[ ! -f "$ROOT_DIR/vendor/lib/linux/libformats.a" ]]; then
    bash "$SCRIPT_DIR/build_vendor.sh"
fi

echo "[1/4] Type-checking PolyCraft 3D..."
"$BLOOD" check

if [[ "$RUN_TESTS" -eq 1 ]]; then
    echo "[1.5/4] Running automated test suite..."
    "$BLOOD" test
fi

PKG_NAME="PolyCraft3D-linux-${ARCH}"
STAGE="$ROOT_DIR/dist/$PKG_NAME"
rm -rf "$STAGE"
mkdir -p "$STAGE"

echo "[2/4] Building native Linux binary..."
"$BLOOD" build polycraft_3d.main -o "$STAGE/PolyCraft3D"
chmod +x "$STAGE/PolyCraft3D"

echo "[3/4] Adding desktop launcher, icon, and user installer..."
cp "$ROOT_DIR/assets/app_icon.png" "$STAGE/polycraft3d.png"
cp "$ROOT_DIR/README.md" "$STAGE/README.md"

cat > "$STAGE/polycraft3d.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=PolyCraft 3D
Comment=Native 3D Model Viewer, Multi-Format Converter, LOD & Texture Optimizer
Exec=polycraft3d %f
Icon=polycraft3d
Terminal=false
Categories=Graphics;3DGraphics;Utility;
MimeType=model/gltf-binary;model/gltf+json;model/obj;model/stl;
EOF

cat > "$STAGE/install.sh" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p "$HOME/.local/bin" "$HOME/.local/share/applications" "$HOME/.local/share/icons/hicolor/512x512/apps"
install -m 755 "$DIR/PolyCraft3D" "$HOME/.local/bin/polycraft3d"
install -m 644 "$DIR/polycraft3d.png" "$HOME/.local/share/icons/hicolor/512x512/apps/polycraft3d.png"
install -m 644 "$DIR/polycraft3d.desktop" "$HOME/.local/share/applications/polycraft3d.desktop"
update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true
echo "PolyCraft 3D installed to ~/.local/bin/polycraft3d"
EOF
chmod +x "$STAGE/install.sh"

echo "[4/4] Creating archive dist/${PKG_NAME}.tar.gz..."
tar -C "$ROOT_DIR/dist" -czf "$ROOT_DIR/dist/${PKG_NAME}.tar.gz" "$PKG_NAME"
ls -lh "$ROOT_DIR/dist/${PKG_NAME}.tar.gz"
