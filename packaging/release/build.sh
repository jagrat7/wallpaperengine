#!/usr/bin/env bash
# Build the release tarball inside an ubuntu:24.04 container.
#
#   bash packaging/release/build.sh            # in the container, from the repo root
#   bash packaging/release/docker-build.sh     # from the host, runs this in docker
#
# Produces, in $OUT_DIR (default dist/):
#   linux-wallpaperengine-<VERSION>-linux-x86_64.tar.gz
#   linux-wallpaperengine-<VERSION>-linux-x86_64.tar.gz.sha256
#
# The tarball holds one directory, linux-wallpaperengine-<VERSION>-linux-x86_64/,
# with everything `cmake --install --component lwe` puts in place, a lib/ folder
# of bundled libraries (see bundle.py), and every ELF stripped.
#
# Environment:
#   BUILD_DIR      cmake build directory (default build)
#   OUT_DIR        where the tarball and checksum go (default dist)
#   SKIP_DEPS=1    don't apt-get the build dependencies
#   JOBS           parallel compile jobs (default nproc)
#   HOST_UID/HOST_GID  chown the build and output directories to this owner when done
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
cd "$repo"

BUILD_DIR="${BUILD_DIR:-build}"
OUT_DIR="${OUT_DIR:-dist}"
JOBS="${JOBS:-$(nproc)}"
GLM_TAG=1.0.1
GLM_COMMIT=0af55ccecd98d4e5a8d1fad7de25ba429d60e863

VERSION="$(head -n1 VERSION | tr -d '[:space:]')"
if [[ ! $VERSION =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    echo "VERSION must hold one line such as 1.2.0 (found '$VERSION')" >&2
    exit 1
fi
NAME="linux-wallpaperengine-${VERSION}-linux-x86_64"

if [ -n "${HOST_UID:-}" ]; then
    trap 'chown -R "$HOST_UID:${HOST_GID:-$HOST_UID}" "$BUILD_DIR" "$OUT_DIR" 2>/dev/null || true' EXIT
fi

if [ "${SKIP_DEPS:-0}" != 1 ]; then
    echo "== dependencies =="
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -qq
    # build tools, then the libraries the engine links, then the ones libcef.so
    # loads, so the bundler can resolve every NEEDED entry while walking the graph
    apt-get install -y -qq --no-install-recommends \
        build-essential cmake git pkg-config ca-certificates python3 patchelf file binutils ispc \
        libgl-dev libegl-dev libglu1-mesa-dev libglew-dev libglfw3-dev \
        libx11-dev libxext-dev libxrandr-dev libxi-dev libxmu-dev libsm-dev libice-dev libxxf86vm-dev \
        libwayland-dev wayland-protocols libdbus-1-dev zlib1g-dev liblz4-dev libfreetype-dev \
        libsdl2-dev libavcodec-dev libavformat-dev libavutil-dev libswscale-dev libswresample-dev \
        libmpv-dev libpulse-dev \
        libnss3 libatk1.0-0t64 libatk-bridge2.0-0t64 libcups2t64 libxcomposite1 libxdamage1 \
        libxkbcommon0 libgbm1 libasound2t64 libpango-1.0-0 libcairo2 libdrm2 libxshmfence1
fi

echo "== glm $GLM_TAG =="
glm_dir="$BUILD_DIR/_deps/glm-$GLM_TAG"
if [ ! -f "$glm_dir/glm/glm.hpp" ]; then
    rm -rf "$glm_dir"
    git clone -q --depth 1 --branch "$GLM_TAG" https://github.com/g-truc/glm.git "$glm_dir"
fi
if [ "$(git -C "$glm_dir" rev-parse HEAD)" != "$GLM_COMMIT" ]; then
    echo "glm $GLM_TAG is not at the expected commit $GLM_COMMIT" >&2
    exit 1
fi
export CPLUS_INCLUDE_PATH="$(cd "$glm_dir" && pwd)${CPLUS_INCLUDE_PATH:+:$CPLUS_INCLUDE_PATH}"

echo "== configure =="
mkdir -p "$BUILD_DIR"
cmake -S . -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -Wno-dev | tee "$BUILD_DIR/configure.log"

# a build that silently lost either of these still compiles, then can't drive a
# Wayland output or render --headless, so stop here instead
if ! grep -q "^WAYLAND_SUPPORT_FOUND:INTERNAL=1" "$BUILD_DIR/CMakeCache.txt"; then
    echo "configure did not find Wayland support" >&2
    exit 1
fi
if ! grep -q "EGL found, enabling --headless" "$BUILD_DIR/configure.log"; then
    echo "configure did not find EGL, so --headless would be missing" >&2
    exit 1
fi

echo "== compile =="
cmake --build "$BUILD_DIR" -j"$JOBS"

echo "== install =="
stage="$BUILD_DIR/release-stage"
rm -rf "$stage"
mkdir -p "$stage"
cmake --install "$BUILD_DIR" --prefix "$stage/$NAME" --component lwe
for exe in linux-wallpaperengine lwe-web-helper lwe-web-service lwe_bc7enc liblinux-wallpaperengine-lib.so; do
    if [ ! -f "$stage/$NAME/$exe" ]; then
        echo "the install is missing $exe" >&2
        exit 1
    fi
done

echo "== bundle =="
python3 -I "$here/bundle.py" "$stage/$NAME"

echo "== package =="
mkdir -p "$OUT_DIR"
tarball="$OUT_DIR/$NAME.tar.gz"
tar -C "$stage" --owner=0 --group=0 --numeric-owner --sort=name -czf "$tarball" "$NAME"
(cd "$OUT_DIR" && sha256sum "$NAME.tar.gz" > "$NAME.tar.gz.sha256")

echo "== smoke test =="
bash "$here/smoke.sh" "$tarball"

echo
echo "built $tarball ($(du -h "$tarball" | cut -f1), unpacked $(du -sh "$stage/$NAME" | cut -f1))"
cat "$OUT_DIR/$NAME.tar.gz.sha256"
