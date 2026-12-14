#!/bin/bash
# Builds Snip.app (universal: Apple silicon + Intel) and Snip-macOS.zip in macos/build.
# Needs macOS 14+ with Xcode or the Command Line Tools.
set -euo pipefail
cd "$(dirname "$0")"

ARCHS=(--arch arm64 --arch x86_64)
swift build -c release "${ARCHS[@]}"
BIN="$(swift build -c release "${ARCHS[@]}" --show-bin-path)/Snip"

APP=build/Snip.app
rm -rf build
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$BIN" "$APP/Contents/MacOS/Snip"
cp Resources/Info.plist "$APP/Contents/Info.plist"
if [ -n "${SNIP_VERSION:-}" ]; then
    /usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $SNIP_VERSION" "$APP/Contents/Info.plist"
fi
if [ -n "${SNIP_BUILD:-}" ]; then
    /usr/libexec/PlistBuddy -c "Set :CFBundleVersion $SNIP_BUILD" "$APP/Contents/Info.plist"
fi

"$BIN" --write-iconset build/AppIcon.iconset
iconutil -c icns build/AppIcon.iconset -o "$APP/Contents/Resources/AppIcon.icns"

# Ad-hoc signature: enough to run locally; not notarized.
codesign --force --deep --sign - "$APP"
codesign --verify --verbose "$APP"

(cd build && ditto -c -k --keepParent Snip.app Snip-macOS.zip)
lipo -info "$APP/Contents/MacOS/Snip"
echo "Built $(pwd)/$APP and build/Snip-macOS.zip"
