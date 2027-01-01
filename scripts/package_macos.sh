#!/usr/bin/env bash
# Builds and packages PolyCraft 3D for macOS (.app bundle + .icns + .dmg + .tar.gz)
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
if [[ ! -f "$ROOT_DIR/vendor/lib/macos/libformats.a" ]]; then
    bash "$SCRIPT_DIR/build_vendor.sh"
fi

echo "[1/5] Type-checking PolyCraft 3D..."
"$BLOOD" check

if [[ "$RUN_TESTS" -eq 1 ]]; then
    echo "[1.5/5] Running automated test suite..."
    "$BLOOD" test
fi

APP_DIR="$ROOT_DIR/dist/PolyCraft 3D.app"
rm -rf "$APP_DIR"
mkdir -p "$APP_DIR/Contents/MacOS" "$APP_DIR/Contents/Resources"

echo "[2/5] Building native macOS binary (Metal + AppKit)..."
"$BLOOD" build polycraft_3d.main -o "$APP_DIR/Contents/MacOS/PolyCraft3D"
chmod +x "$APP_DIR/Contents/MacOS/PolyCraft3D"

echo "[3/5] Generating macOS AppIcon.icns..."
ICONSET="$ROOT_DIR/dist/AppIcon.iconset"
rm -rf "$ICONSET"
mkdir -p "$ICONSET"
SRC_PNG="$ROOT_DIR/assets/app_icon.png"
for sz in 16 32 128 256 512; do
    sips -z "$sz" "$sz" "$SRC_PNG" --out "$ICONSET/icon_${sz}x${sz}.png" >/dev/null
    sz2=$((sz * 2))
    if [[ "$sz2" -le 512 ]]; then
        sips -z "$sz2" "$sz2" "$SRC_PNG" --out "$ICONSET/icon_${sz}x${sz}@2x.png" >/dev/null
    else
        cp "$SRC_PNG" "$ICONSET/icon_${sz}x${sz}@2x.png"
    fi
done
iconutil -c icns "$ICONSET" -o "$APP_DIR/Contents/Resources/AppIcon.icns"
rm -rf "$ICONSET"

echo "[4/5] Writing Info.plist & ad-hoc signing .app bundle..."
cat > "$APP_DIR/Contents/Info.plist" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>en</string>
    <key>CFBundleDisplayName</key>
    <string>PolyCraft 3D</string>
    <key>CFBundleExecutable</key>
    <string>PolyCraft3D</string>
    <key>CFBundleIconFile</key>
    <string>AppIcon</string>
    <key>CFBundleIdentifier</key>
    <string>dev.polycraft.3d</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>PolyCraft 3D</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>1.1.0</string>
    <key>CFBundleVersion</key>
    <string>2</string>
    <key>LSMinimumSystemVersion</key>
    <string>13.0</string>
    <key>NSHighResolutionCapable</key>
    <true/>
    <key>CFBundleDocumentTypes</key>
    <array>
        <dict>
            <key>CFBundleTypeName</key>
            <string>3D Model</string>
            <key>CFBundleTypeRole</key>
            <string>Viewer</string>
            <key>CFBundleTypeExtensions</key>
            <array>
                <string>glb</string>
                <string>gltf</string>
                <string>fbx</string>
                <string>obj</string>
                <string>stl</string>
                <string>ply</string>
            </array>
        </dict>
    </array>
</dict>
</plist>
EOF

codesign --force --deep --sign - "$APP_DIR"

echo "[5/5] Packaging macOS .dmg and .tar.gz..."
DMG_STAGE="$ROOT_DIR/dist/dmg_stage"
rm -rf "$DMG_STAGE"
mkdir -p "$DMG_STAGE"
cp -R "$APP_DIR" "$DMG_STAGE/"
ln -s /Applications "$DMG_STAGE/Applications"

DMG_OUT="$ROOT_DIR/dist/PolyCraft3D-macos-${ARCH}.dmg"
TAR_OUT="$ROOT_DIR/dist/PolyCraft3D-macos-${ARCH}.tar.gz"
rm -f "$DMG_OUT" "$TAR_OUT"
hdiutil create -volname "PolyCraft 3D" -srcfolder "$DMG_STAGE" -ov -format UDZO "$DMG_OUT"
rm -rf "$DMG_STAGE"
tar -C "$ROOT_DIR/dist" -czf "$TAR_OUT" "PolyCraft 3D.app"

ls -lh "$DMG_OUT" "$TAR_OUT"
