#!/usr/bin/env bash
# Build and install the engine for the current user.
#
#   bash install.sh
#
# Tested on CachyOS (KDE Plasma and Hyprland). It should work on any current
# Arch-family system; other distributions are not covered yet.
#
# Nothing here is installed system-wide except the packages pacman fetches.
# The engine lands in ~/.local/lib/lwe-engine and the commands in ~/.local/bin.
set -euo pipefail

ENGINE_HOME="$HOME/.local/lib/lwe-engine"

if [ ! -f CMakeLists.txt ]; then
    echo "run this from the repository root (CMakeLists.txt expected)" >&2
    exit 1
fi

(
    LC_ALL=C
    first="" rest="" shown="" nul="" in_first=1
    if [ -f VERSION ]; then
        while IFS= read -r -d '' -n 1 byte; do
            if [ -z "$byte" ]; then
                nul=1
                if [ -n "$in_first" ]; then shown+="\\x00"; fi
            elif [ -z "$in_first" ]; then
                rest+="$byte"
            elif [ "$byte" = $'\n' ]; then
                in_first=""
            else
                first+="$byte"
                case "$byte" in
                    "\\" | "'") shown+="\\$byte" ;;
                    $'\t') shown+="\\t" ;;
                    $'\r') shown+="\\r" ;;
                    [[:print:]]) shown+="$byte" ;;
                    *) printf -v code '\\x%02x' "'$byte"; shown+="$code" ;;
                esac
            fi
        done < VERSION
    fi
    first_pattern=$'^[0-9]+\\.[0-9]+\\.[0-9]+\r?$'
    rest_pattern=$'^(\r?\n)*\r?$'
    if [ -n "$nul" ] || [[ ! $first =~ $first_pattern ]] || [[ ! $rest =~ $rest_pattern ]]; then
        echo "install.sh: VERSION must hold one line such as 1.2.0 (found: '$shown')" >&2
        exit 1
    fi
) || exit 1

# The texture compressor is built through ispc, which targets x86-64. The rest
# of the engine is not known to work anywhere else because it has never been
# tested there, so refuse early instead of failing deep in the build.
if [ "$(uname -m)" != "x86_64" ]; then
    echo "This project is x86-64 only. Detected: $(uname -m)." >&2
    exit 1
fi

if ! command -v pacman >/dev/null 2>&1; then
    echo "This installer is for Arch-family systems (it uses pacman)." >&2
    echo "On other distributions, install the dependencies listed in the README" >&2
    echo "and build with cmake by hand." >&2
    exit 1
fi

echo "== step 1/4: dependencies =="
echo "pacman will list what it plans to install and ask you to confirm. Nothing"
echo "is installed without your approval."
sudo pacman -S --needed \
    base-devel cmake git pkgconf \
    mesa glu glew glfw glm \
    libx11 libxext libxrandr libxi libxmu libsm libice \
    wayland wayland-protocols dbus \
    lz4 freetype2 \
    sdl2-compat ffmpeg mpv libpulse \
    python ispc

echo
echo "== step 2/4: configuring the build =="
echo "This downloads the Chromium Embedded Framework, which is a few hundred"
echo "megabytes, so the first run takes a while on a slow connection. This is"
echo "necessary to run WEB wallpapers, which run in a CEF environment."
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release

# A build without the Wayland driver starts and then cannot drive any output,
# which looks like a black screen rather than an error. Catch it here instead.
if ! grep -q "^WAYLAND_SUPPORT_FOUND:INTERNAL=1" build/CMakeCache.txt; then
    echo "ERROR: Wayland support was not detected by the configure step." >&2
    echo "Install wayland and wayland-protocols, then re-run install.sh." >&2
    exit 1
fi

echo
echo "== step 3/4: compiling =="
echo "This is the long part. It uses all cores available."
make -C build -j"$(nproc)"

echo
echo "== step 4/4: installing the engine to ~/.local =="
# cmake --install rather than a plain copy: it installs only the lwe component, with
# permissions; each binary already looks for its libraries in its own directory
# ($ORIGIN), so the install keeps working after the build directory is gone
mkdir -p "$ENGINE_HOME" "$HOME/.local/bin"
cmake --install build --prefix "$ENGINE_HOME" --component lwe
ln -sf "$ENGINE_HOME/linux-wallpaperengine" "$HOME/.local/bin/linux-wallpaperengine"
ln -sf "$ENGINE_HOME/linux-wallpaperengine" "$HOME/.local/bin/lwe"
ln -sf "$ENGINE_HOME/lwe-web-service" "$HOME/.local/bin/lwe-web-service"

if [ ! -f "$ENGINE_HOME/lwe_bc7enc" ]; then
    echo "ERROR: the texture-compression tool did not build." >&2
    echo "It needs ispc, which the dependency step installs." >&2
    exit 1
fi
ln -sf "$ENGINE_HOME/lwe_bc7enc" "$HOME/.local/bin/lwe_bc7enc"

case ":$PATH:" in
    *":$HOME/.local/bin:"*) ;;
    *) echo "NOTE: add ~/.local/bin to your PATH to run the installed commands." ;;
esac

echo
echo "Done. Run the engine with: linux-wallpaperengine --help"
echo "Wallpapers need Wallpaper Engine's assets from a Steam install of"
echo "Wallpaper Engine."
