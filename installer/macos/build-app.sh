#!/bin/bash
# Public entry and native steps used by the common build driver.
set -euo pipefail
cd -P "$(dirname "$0")/../.."

if [[ "${1:-}" != --stage ]]; then
    args=(build)
    for flag in "$@"; do
        case "$flag" in
            --skip-build) args+=(--skip-build) ;;
            --dmg) args+=(--archive) ;;
            *) echo "Usage: $0 [--skip-build] [--dmg]" >&2; exit 2 ;;
        esac
    done
    [[ "$(uname -s)" == Darwin ]] || { echo "Run on macOS" >&2; exit 1; }
    exec python3 scripts/build.py "${args[@]}"
fi

out=$2
version=$3
mode=$4
[[ "$out" == "$PWD/build/.stage-"*/files && -d "$out" ]] || exit 2
stage=$(dirname "$out")
app="$out/cliptools.app"
if [[ "$mode" == dmg ]]; then
    mkdir "$stage/image"
    ditto "$app" "$stage/image/cliptools.app"
    codesign --verify --strict --deep "$stage/image/cliptools.app"
    ln -s /Applications "$stage/image/Applications"
    dmg="$out/cliptools-$version-macos.dmg"
    hdiutil create -quiet -format UDZO -volname cliptools -srcfolder "$stage/image" "$dmg"
    hdiutil verify -quiet "$dmg"
    exit 0
fi
[[ "$mode" == app ]] || exit 2
contents="$app/Contents"
resources="$contents/Resources"
mkdir -p "$contents"/{MacOS,Helpers,Library/LaunchAgents} "$resources/fonts"
install -m 755 "$out/cliptools" "$contents/MacOS/cliptools"
cp installer/macos/Info.plist "$contents/"
plutil -insert CFBundleVersion -string "$version" "$contents/Info.plist"
plutil -insert CFBundleShortVersionString -string "$version" "$contents/Info.plist"
cp installer/macos/com.flygethu.cliptools.login.plist "$contents/Library/LaunchAgents/"
plutil -lint "$contents/Info.plist" "$contents"/Library/LaunchAgents/*.plist
cp platform/win/fonts/JetBrainsMono-{Regular.ttf,Bold.ttf,OFL.txt} "$resources/fonts/"

# The largest representation in the source ICO is 256px. Let ImageIO
# select it once, then produce matching standard and Retina representations.
icons="$stage/cliptools.iconset"
mkdir "$icons"
sips -s format png platform/win/cliptools.ico --out "$stage/original.png" >/dev/null
for size in 16 32 128 256 512; do
    path="$icons/icon_${size}x${size}"
    sips -z "$size" "$size" "$stage/original.png" --out "$path.png" >/dev/null
    sips -z "$((size * 2))" "$((size * 2))" "$stage/original.png" --out "$path@2x.png" >/dev/null
done
iconutil -c icns "$icons" -o "$resources/cliptools.icns"

helper="$contents/Helpers/cliptools-grpc"
mv "$out/cliptools-grpc" "$helper"
mv "$out/grpc-notices.txt" "$resources/grpc-notices.txt"
# The driver verifies the entire bundle, including nested code, before publication.
codesign --force --sign - "$helper"
codesign --force --sign - "$app"
