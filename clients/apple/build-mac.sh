#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
out="${1:?Pass an absolute output directory outside the source tree}"
[[ "$out" == /* ]] || exit 2
mkdir -p "$out"
out="$(cd "$out" && pwd -P)"
case "$out/" in "$(pwd -P)/"*) echo 'Choose an external output directory' >&2; exit 2;; esac
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export MACOSX_DEPLOYMENT_TARGET=13.0
cp Info.plist "$tmp/cli.plist"
plutil -replace CFBundleExecutable -string fastota "$tmp/cli.plist"
plutil -replace CFBundleIdentifier -string org.fastota.sender.cli "$tmp/cli.plist"
plutil -remove CFBundleIconFile "$tmp/cli.plist"
swift build --scratch-path "$tmp" -c release --product fastota \
  -Xlinker -sectcreate -Xlinker __TEXT -Xlinker __info_plist -Xlinker "$tmp/cli.plist"
cp "$tmp/release/fastota" "$out/fastota"
# Remove SwiftPM object names and machine-specific debug paths before signing.
/usr/bin/strip -S -x "$out/fastota"
codesign -fs "${SIGN_IDENTITY:--}" --options runtime "$out/fastota"
codesign --verify --strict "$out/fastota"
if [[ "${CLI_ONLY:-0}" == 1 ]]; then exit 0; fi
swift build --scratch-path "$tmp" -c release --product FastOTA
app="$out/FastOTA.app"
mkdir -p "$app/Contents/MacOS"
cp "$tmp/release/FastOTA" "$app/Contents/MacOS/FastOTA"
/usr/bin/strip -S -x "$app/Contents/MacOS/FastOTA"
cp Info.plist "$app/Contents/"
mkdir -p "$tmp/FastOTA.iconset" "$app/Contents/Resources"
for size in 16 32 128 256 512; do
    for scale in 1 2; do
        suffix=""
        if [[ "$scale" == 2 ]]; then suffix="@2x"; fi
        sips -Z "$((size * scale))" Assets.xcassets/AppIcon.appiconset/FastOTA.png \
          --out "$tmp/FastOTA.iconset/icon_${size}x${size}${suffix}.png" >/dev/null
    done
done
iconutil -c icns "$tmp/FastOTA.iconset" -o "$app/Contents/Resources/FastOTA.icns"
codesign -fs "${SIGN_IDENTITY:--}" --options runtime "$app"
codesign --verify --strict "$app"
