#!/bin/bash
# Use a unique Keychain account for this invocation, including Blood's test processes.
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/cliptools-tests.XXXXXXXX")
tmp=$(cd "$tmp" && pwd -P)
trap 'rm -rf "$tmp"' EXIT
# The Blood test executable and the ad-hoc signed app have different Keychain ACLs.
# Each binary gets its own directory and account, removed even when a check fails.
with_account() (
    service=com.flygethu.cliptools.http.v1
    export CLIPTOOLS_DATA_DIR="$tmp/$1"
    shift
    mkdir -m 700 "$CLIPTOOLS_DATA_DIR"
    account=$(printf %s "$CLIPTOOLS_DATA_DIR" | shasum -a 256 | awk '{print $1}')
    if security find-generic-password -s "$service" -a "$account" >/dev/null 2>&1; then
        echo "Test account already exists" >&2
        exit 1
    fi
    cleanup_account() {
        if security find-generic-password -s "$service" -a "$account" >/dev/null 2>&1; then
            security delete-generic-password -s "$service" -a "$account" >/dev/null
        fi
    }
    trap cleanup_account EXIT
    "$@"
)
blood check
blood lint
with_account blood env BLOOD_NO_VERDICT_CACHE=1 blood test --fail-fast

if [[ "${1:-}" == --shared ]]; then exit 0; fi
bash installer/macos/build-app.sh
for binary in build/cliptools.app/Contents/{MacOS/cliptools,Helpers/cliptools-update}; do
    xcrun vtool -show-build "$binary" | tee "$tmp/target"
    grep -Eq "minos (1[0-4]\.|15\.0(\.0)?$)" "$tmp/target"
done
python3 scripts/build.py check
contents=build/cliptools.app/Contents
# A binary extracted from a signed .app loses the Info.plist and resource seal
# that Keychain checks when it creates the ACL for the first saved request.
ditto build/cliptools.app "$tmp/cliptools.app"
codesign --verify --strict --deep "$tmp/cliptools.app"
with_account data python3 tests/api_workspace.py "$tmp/cliptools.app/Contents/MacOS/cliptools"

flags=(-fobjc-arc -std=c23 -Wall -Wextra -Werror -mmacosx-version-min=15.0)
clang "${flags[@]}" -fsyntax-only platform/mac/*.m
for name in clipboard shot editor storage storage_workspace; do
    clang "${flags[@]}" "tests/macos/$name.m" -o "$tmp/$name" -framework AppKit \
        -framework Foundation -framework Security -framework CoreGraphics \
        -framework UniformTypeIdentifiers -framework ImageIO -framework ScreenCaptureKit
    "$tmp/$name"
done
# The isolated paste simulation has no link to AppKit, AX or CoreGraphics.
clang "${flags[@]}" -fblocks tests/macos/paste.m -framework Foundation -o "$tmp/paste"
"$tmp/paste"
python3 tests/macos/transport.py
