#!/bin/bash
# Package a local macOS build without changing package.blood or registering a login item.
set -euo pipefail

skip_build=false
make_dmg=false
for flag in "$@"; do
    case "$flag" in
        --skip-build) skip_build=true ;;
        --dmg) make_dmg=true ;;
        *) echo "Usage: $0 [--skip-build] [--dmg]" >&2; exit 2 ;;
    esac
done

cd "$(dirname "$0")/../.."
out="$PWD/build"
version=$(sed -nE 's/^[[:space:]]*version:[[:space:]]*"([0-9]+\.[0-9]+\.[0-9]+)".*/\1/p' package.blood)
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Invalid version in package.blood" >&2; exit 1; }
mkdir -p "$out"
if ! "$skip_build"; then
    blood build cliptools.main -o ./build/cliptools
fi
[[ -x "$out/cliptools" ]] || { echo "Missing build/cliptools" >&2; exit 1; }

stage=$(mktemp -d "$out/.macos.XXXXXXXX")
app="$stage/image/cliptools.app"
contents="$app/Contents"
resources="$contents/Resources"
destination="$out/cliptools.app"
cleanup() {
    if [[ -e "$stage/previous.app" && ! -e "$destination" ]]; then
        mv "$stage/previous.app" "$destination"
    fi
    find "$stage" -depth -delete
}
trap cleanup EXIT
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

# The helper is started by absolute bundle path. Keep its license list in
# sync with the actual packages compiled for this host, including Go itself.
helper="$contents/Helpers/cliptools-grpc"
(
    cd platform/grpc
    go build -mod=readonly -buildvcs=false -trimpath -ldflags '-s -w' -o "$helper" .
    go list -mod=readonly -deps -f '{{with .Module}}{{if not .Main}}{{.Path}} {{.Version}}|{{.Dir}}{{end}}{{end}}' . |
        LC_ALL=C sort -u > "$stage/modules"
    {
        printf 'Go\n'
        goroot=$(go env GOROOT)
        # Homebrew places LICENSE beside libexec.
        if [[ -f "$goroot/LICENSE" ]]; then cat "$goroot/LICENSE"; else cat "$goroot/../LICENSE"; fi
        while IFS='|' read -r name directory; do
            [[ -n "$name" ]] || continue
            printf '\n%s\n' "$name"
            license="$directory/LICENSE"
            if [[ ! -f "$license" ]]; then license="$directory/LICENSE.md"; fi
            if [[ ! -f "$license" ]]; then license="$directory/LICENCE"; fi
            cat "$license"
            for notice in "$directory"/NOTICE*; do
                if [[ -f "$notice" ]]; then cat "$notice"; fi
            done
        done < "$stage/modules"
    } > "$resources/grpc-notices.txt"
)

# Sign nested code first, then seal the application. This is an ad hoc
# signature for local development.
codesign --force --sign - "$helper"
codesign --force --sign - "$app"
codesign --verify --strict --deep --verbose "$app"
if "$make_dmg"; then
    ln -s /Applications "$stage/image/Applications"
    dmg="cliptools-$version-macos.dmg"
    hdiutil create -quiet -format UDZO -volname cliptools -srcfolder "$stage/image" "$stage/$dmg"
    hdiutil verify -quiet "$stage/$dmg"
fi
if [[ -e "$destination" ]]; then
    if [[ -L "$destination" || "$(plutil -extract CFBundleIdentifier raw "$destination/Contents/Info.plist")" != com.flygethu.cliptools.native ]]; then
        echo "Unexpected existing bundle at $destination" >&2
        exit 1
    fi
    mv "$destination" "$stage/previous.app"
fi
mv "$app" "$destination"
echo "$destination"
if "$make_dmg"; then
    mv "$stage/$dmg" "$out/$dmg"
    echo "$out/$dmg"
fi
