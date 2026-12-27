#!/usr/bin/env bash
# Only for a disposable GitHub-hosted Ubuntu runner.
set -euo pipefail
: "${RUNNER_TEMP:?}"
sudo apt-get update -q
sudo apt-get install -y --no-install-recommends \
  clang-19 pkg-config libgtk-3-dev libgtksourceview-4-dev libx11-dev libssl-dev \
  libxcb1-dev libxcb-randr0-dev libwayland-dev libxkbcommon-dev \
  libfontconfig-dev libfreetype-dev libharfbuzz-dev libnghttp2-dev zlib1g-dev \
  libvulkan1 mesa-vulkan-drivers xvfb xauth xdotool weston fonts-noto-cjk

cd "$RUNNER_TEMP"
curl -fsSL --proto '=https' --retry 3 -o wgpu.zip \
  https://github.com/gfx-rs/wgpu-native/releases/download/v29.0.0.0/wgpu-linux-x86_64-release.zip
echo 'cf614af80f23c6364a13f6569e7ae4ca7367ebf6062e3d3d6e80e205264636b4  wgpu.zip' | sha256sum -c -
unzip -q wgpu.zip 'include/webgpu/*.h' 'lib/libwgpu_native.so' -d wgpu
sudo install -d /usr/local/include/webgpu /usr/local/lib
sudo install -m 644 wgpu/include/webgpu/*.h /usr/local/include/webgpu/
sudo install -m 755 wgpu/lib/libwgpu_native.so /usr/local/lib/

# Ubuntu 24.04 ships libcurl without the WebSocket feature.
curl -fsSL --proto '=https' --retry 3 -o curl.tar.xz \
  https://github.com/curl/curl/releases/download/curl-8_24_0/curl-8.24.0.tar.xz
echo 'fc2186817a3966cc99567da5d7284bcd5ed0538d654a634f666ebeeeebe4b174  curl.tar.xz' | sha256sum -c -
tar -xf curl.tar.xz
cd curl-8.24.0
./configure --prefix=/usr/local --with-openssl --with-zlib --with-nghttp2 --without-libpsl \
  --enable-websockets --enable-versioned-symbols --disable-static --disable-ldap --disable-ldaps \
  --disable-docs --disable-manual --silent
make -s -j"$(nproc)"
sudo make -s install
sudo ldconfig
/usr/local/bin/curl-config --protocols | grep -Fx WS
/usr/local/bin/curl-config --protocols | grep -Fx WSS
echo 'BLOOD_CC=/usr/bin/clang-19' >> "$GITHUB_ENV"
