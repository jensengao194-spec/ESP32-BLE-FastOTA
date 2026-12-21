#!/bin/bash
# Unsigned iPhone app plus simulator launch check. Use Xcode to sign for a device.
set -euo pipefail
cd "$(dirname "$0")"
out="${1:?Choose an absolute output directory outside the source tree}"
[[ "$out" == /* ]] || exit 2
mkdir -p "$out"
out="$(cd "$out" && pwd -P)"
case "$out/" in "$(pwd -P)/"*) echo "Choose an external output directory" >&2; exit 2;; esac
temp=$(mktemp -d)
udid=""
function cleanup_fastota_simulator {
    if [[ -n "$udid" ]]; then
        xcrun simctl shutdown "$udid" >/dev/null 2>&1 || true
        xcrun simctl delete "$udid" >/dev/null 2>&1 || true
    fi
    rm -rf "$temp"
}
trap cleanup_fastota_simulator EXIT
for type in iphonesimulator iphoneos; do
    destination="generic/platform=iOS"
    if [[ "$type" == iphonesimulator ]]; then destination="$destination Simulator"; fi
    xcodebuild -project FastOTA.xcodeproj -scheme FastOTA -configuration Release \
        -destination "$destination" -derivedDataPath "$temp/$type" CODE_SIGNING_ALLOWED=NO build
    app="$temp/$type/Build/Products/Release-$type/FastOTA.app"
    test -x "$app/FastOTA"
    plutil -extract NSBluetoothAlwaysUsageDescription raw "$app/Info.plist" >/dev/null
    name="FastOTA-iOS-unsigned"
    if [[ "$type" == iphonesimulator ]]; then name="FastOTA-iOS-simulator"; fi
    mkdir "$temp/$name"
    ditto "$app" "$temp/$name/FastOTA.app"
    cp README.md ../../LICENSE ../../NOTICE.md "$temp/$name/"
    ditto -c -k --keepParent "$temp/$name" "$out/$name.zip"
done
if [[ "${FASTOTA_SIMULATOR_CHECK:-0}" == 1 ]]; then
    # Create a disposable simulator. Leave pre-existing devices alone.
    runtime=$(xcrun simctl list runtimes -j | python3 -c 'import sys,json; print([r["identifier"] for r in json.load(sys.stdin)["runtimes"] if r.get("isAvailable") and ".iOS-" in r["identifier"]][-1])')
    device=$(xcrun simctl list devicetypes -j | python3 -c 'import sys,json; data=json.load(sys.stdin)["devicetypes"]; print(next(d["identifier"] for d in data if d["name"] in ("iPhone 16","iPhone 16 Pro","iPhone 15")))')
    udid=$(xcrun simctl create FastOTA-CI "$device" "$runtime")
    xcrun simctl boot "$udid"
    xcrun simctl bootstatus "$udid" -b
    xcrun simctl install "$udid" "$temp/FastOTA-iOS-simulator/FastOTA.app"
    for lang in en zh-Hans; do
        xcrun simctl launch --terminate-running-process "$udid" org.fastota.sender -AppleLanguages "($lang)"
        sleep 2
        xcrun simctl io "$udid" screenshot "$out/ios-$lang.png"
    done
fi
