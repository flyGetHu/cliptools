#!/bin/bash
# Use a unique Keychain account for this invocation, including Blood's test processes.
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/cliptools-tests.XXXXXXXX")
tmp=$(cd "$tmp" && pwd -P)
export CLIPTOOLS_DATA_DIR="$tmp/data"
mkdir -m 700 "$CLIPTOOLS_DATA_DIR"
service=com.flygethu.cliptools.http.v1
account=$(printf %s "$CLIPTOOLS_DATA_DIR" | shasum -a 256 | awk '{print $1}')
cleanup() {
    if security find-generic-password -s "$service" -a "$account" >/dev/null 2>&1; then
        security delete-generic-password -s "$service" -a "$account" >/dev/null
    fi
    rm -rf "$tmp"
}
if security find-generic-password -s "$service" -a "$account" >/dev/null 2>&1; then
    rmdir "$CLIPTOOLS_DATA_DIR" "$tmp"
    echo "Test account already exists" >&2
    exit 1
fi
trap cleanup EXIT
blood check
blood lint
BLOOD_NO_VERDICT_CACHE=1 blood test

go -C platform/grpc mod verify
go -C platform/grpc vet ./...
go -C platform/grpc test -count=1 ./...
if [[ "${1:-}" == --shared ]]; then exit 0; fi
bash installer/macos/build-app.sh
python3 scripts/build.py check
contents=build/cliptools.app/Contents
install -m 755 "$contents/MacOS/cliptools" "$tmp/cliptools"
python3 tests/api_workspace.py "$tmp/cliptools"

flags=(-fobjc-arc -std=c23 -Wall -Wextra -Werror -mmacosx-version-min=15.0)
clang "${flags[@]}" -fsyntax-only platform/mac/*.m
for name in clipboard editor storage storage_workspace vault; do
    clang "${flags[@]}" "tests/macos/$name.m" -o "$tmp/$name" -framework AppKit \
        -framework Foundation -framework Security -framework CoreGraphics \
        -framework UniformTypeIdentifiers -framework ImageIO
    "$tmp/$name"
done
# The isolated paste simulation has no link to AppKit, AX or CoreGraphics.
clang "${flags[@]}" -fblocks tests/macos/paste.m -framework Foundation -o "$tmp/paste"
"$tmp/paste"
python3 tests/vault/e2e.py "$contents/Helpers/cliptools-grpc" "$contents/MacOS/cliptools"
python3 tests/macos/transport.py
