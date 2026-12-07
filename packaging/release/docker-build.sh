#!/usr/bin/env bash
# Run build.sh in a throwaway ubuntu:24.04 container, as CI does.
#
#   bash packaging/release/docker-build.sh
#
# The repo is mounted at /src. BUILD_DIR, when set to a host path, is mounted as the
# build directory instead of <repo>/build (handy when the repo sits on a small tmpfs).
# The tarball lands in <repo>/dist.
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build_dir="${BUILD_DIR:-$repo/build}"
mkdir -p "$build_dir" "$repo/dist"

exec "${DOCKER:-docker}" run --rm \
    -v "$repo:/src" -v "$(realpath "$build_dir"):/src/build" -w /src \
    -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" ${JOBS:+-e JOBS="$JOBS"} \
    ubuntu:24.04 bash packaging/release/build.sh
