#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build-linux"
DIST_DIR="${ROOT_DIR}/dist/linux"
OFFICIAL_DIR="${ROOT_DIR}/Official-release/Linux"
DO_INSTALL=0

for arg in "$@"; do
    case "$arg" in
        --install) DO_INSTALL=1 ;;
        -h|--help)
            echo "Usage: $0 [--install]"
            echo "  Builds TikLite for Ubuntu/Linux (OBS Studio 30-33, x86_64),"
            echo "  verifies ABI via dlopen, and creates .deb and .tar.gz packages in Official-release/Linux/."
            echo "  --install  Also installs tiklite.so into ~/.config/obs-studio/plugins/tiklite/"
            exit 0
            ;;
    esac
done

APP_VERSION="$(grep -E '^\s*version\s*=' "${ROOT_DIR}/Cargo.toml" | head -n1 | sed -E 's/.*"([^"]+)".*/\1/')"
APP_VERSION="${APP_VERSION:-1.1.1}"
ARCH="$(dpkg --print-architecture 2>/dev/null || echo amd64)"

echo "=== Building TikLite v${APP_VERSION} for Ubuntu/Linux (${ARCH}) ==="

# 1. Check required tools and system headers
missing=()
command -v cargo >/dev/null 2>&1 || missing+=("rust/cargo (https://rustup.rs)")
command -v cmake >/dev/null 2>&1 || missing+=("cmake")
command -v g++ >/dev/null 2>&1 || missing+=("build-essential")
if [ ! -f /usr/include/obs/obs-module.h ] && [ ! -f /usr/local/include/obs/obs-module.h ]; then
    missing+=("libobs-dev")
fi
if ! dpkg -s qt6-base-dev >/dev/null 2>&1 && [ ! -d /usr/lib/x86_64-linux-gnu/cmake/Qt6 ]; then
    missing+=("qt6-base-dev")
fi

if [ "${#missing[@]}" -gt 0 ]; then
    echo "Missing build dependencies: ${missing[*]}"
    echo "Install on Ubuntu with:"
    echo "  sudo apt update && sudo apt install -y build-essential cmake ninja-build pkg-config qt6-base-dev libobs-dev"
    echo "  curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh"
    exit 1
fi

cd "${ROOT_DIR}"

# 2. Run Rust unit tests and compile release staticlib
echo "[1/4] Running Rust tests and building tiklite_engine v${APP_VERSION}..."
cargo test
cargo build --release

# 3. Compile C++/Qt6 OBS plugin (tiklite.so)
echo "[2/4] Compiling tiklite.so..."
rm -f "${BUILD_DIR}/tiklite.so"
GENERATOR_ARGS=()
if command -v ninja >/dev/null 2>&1; then
    GENERATOR_ARGS=(-G Ninja)
fi
cmake -S "${ROOT_DIR}/plugin" -B "${BUILD_DIR}" "${GENERATOR_ARGS[@]}" -DCMAKE_BUILD_TYPE=Release
cmake --build "${BUILD_DIR}" --parallel

PLUGIN_SO="${BUILD_DIR}/tiklite.so"
if [ ! -f "${PLUGIN_SO}" ]; then
    echo "ERROR: Expected plugin output not found: ${PLUGIN_SO}"
    exit 1
fi

# 4. Verify ABI via dlopen + direct DT_NEEDED check + clean-room check
echo "[3/4] Verifying tiklite.so ABI and direct shared library links..."
NEEDED_LIBS="$(readelf -d "${PLUGIN_SO}" | grep '(NEEDED)' || true)"
echo "${NEEDED_LIBS}"
if echo "${NEEDED_LIBS}" | grep -qi "libssl\|obs-browser"; then
    echo "ERROR: Unexpected direct libssl or obs-browser dependency found!"
    exit 1
fi
if strings "${PLUGIN_SO}" | grep -q "obs_browser_create_qcef"; then
    echo "ERROR: Unexpected obs-browser symbol found!"
    exit 1
fi

VERIFY_BIN="${BUILD_DIR}/verify_abi"
cat <<'EOF' > "${BUILD_DIR}/verify_abi.c"
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        fprintf(stderr, "dlopen failed: %s\n", dlerror());
        return 1;
    }
    uint32_t (*ver_fn)(void) = (uint32_t (*)(void))dlsym(h, "obs_module_ver");
    const char *(*name_fn)(void) = (const char *(*)(void))dlsym(h, "obs_module_name");
    void *load_fn = dlsym(h, "obs_module_load");
    if (!ver_fn || !name_fn || !load_fn) {
        fprintf(stderr, "Missing required OBS module exports!\n");
        dlclose(h);
        return 1;
    }
    uint32_t v = ver_fn();
    printf("ABI OK: ver=%u.%u.%u name='%s'\n", (v >> 24) & 0xFF, (v >> 16) & 0xFF, v & 0xFFFF, name_fn());
    dlclose(h);
    return 0;
}
EOF
gcc "${BUILD_DIR}/verify_abi.c" -ldl -o "${VERIFY_BIN}"
"${VERIFY_BIN}" "${PLUGIN_SO}"

# 5. Package universal .tar.gz and Ubuntu .deb
echo "[4/4] Packaging .tar.gz and .deb in Official-release/Linux/..."
rm -rf "${DIST_DIR}"
mkdir -p "${OFFICIAL_DIR}"

# Universal tar.gz (works on Ubuntu, Mint, Pop!_OS, Fedora, Arch, Flatpak)
TAR_STAGE="${DIST_DIR}/tar"
mkdir -p "${TAR_STAGE}/tiklite/bin/64bit" "${TAR_STAGE}/tiklite/data/locale"
cp "${PLUGIN_SO}" "${TAR_STAGE}/tiklite/bin/64bit/tiklite.so"
cp "${ROOT_DIR}/data/locale/en-US.ini" "${TAR_STAGE}/tiklite/data/locale/en-US.ini"
cat <<EOF > "${TAR_STAGE}/README-LINUX.txt"
TikLite v${APP_VERSION} - Linux x86_64 (OBS Studio 30-33)

Installation (User, no sudo required):
1. Close OBS Studio.
2. Standard Linux OBS (Ubuntu apt/PPA, Fedora, Arch, Mint):
   Extract the 'tiklite' folder into:
   ~/.config/obs-studio/plugins/

3. Flatpak OBS Studio:
   Extract the 'tiklite' folder into:
   ~/.var/app/com.obsproject.Studio/config/obs-studio/plugins/

4. Open OBS Studio -> Settings -> Stream -> Service -> select "TikTok Live".
EOF

TAR_OUT="${OFFICIAL_DIR}/TikLite-${APP_VERSION}-linux-x86_64.tar.gz"
tar -czf "${TAR_OUT}" -C "${TAR_STAGE}" tiklite README-LINUX.txt
echo "  Portable tar.gz: ${TAR_OUT} ($(stat -c%s "${TAR_OUT}") bytes)"

# Ubuntu / Debian .deb package
if command -v dpkg-deb >/dev/null 2>&1; then
    DEB_STAGE="${DIST_DIR}/deb"
    mkdir -p "${DEB_STAGE}/DEBIAN"
    mkdir -p "${DEB_STAGE}/usr/lib/x86_64-linux-gnu/obs-plugins"
    mkdir -p "${DEB_STAGE}/usr/share/obs/obs-plugins/tiklite/locale"
    cp "${PLUGIN_SO}" "${DEB_STAGE}/usr/lib/x86_64-linux-gnu/obs-plugins/tiklite.so"
    cp "${ROOT_DIR}/data/locale/en-US.ini" "${DEB_STAGE}/usr/share/obs/obs-plugins/tiklite/locale/en-US.ini"
    chmod 0644 "${DEB_STAGE}/usr/lib/x86_64-linux-gnu/obs-plugins/tiklite.so"
    chmod 0644 "${DEB_STAGE}/usr/share/obs/obs-plugins/tiklite/locale/en-US.ini"

    INSTALLED_KB="$(du -sk "${DEB_STAGE}/usr" | awk '{print $1}')"
    cat <<EOF > "${DEB_STAGE}/DEBIAN/control"
Package: tiklite-obs
Version: ${APP_VERSION}
Section: video
Priority: optional
Architecture: ${ARCH}
Installed-Size: ${INSTALLED_KB}
Depends: obs-studio (>= 30.0.0) | libobs0t64 | libobs0
Maintainer: sergioregar <https://github.com/sergioregar/TikLite>
Homepage: https://github.com/sergioregar/TikLite
Description: TikTok Live streaming plugin for OBS Studio
 Stream to TikTok Live directly from OBS Studio 30-33 with built-in
 account sign-in, broadcast presets, and a native TikTok Live Chat dock.
EOF

    DEB_OUT="${OFFICIAL_DIR}/TikLite-${APP_VERSION}-ubuntu-${ARCH}.deb"
    dpkg-deb --build --root-owner-group "${DEB_STAGE}" "${DEB_OUT}"
    echo "  Ubuntu .deb:     ${DEB_OUT} ($(stat -c%s "${DEB_OUT}") bytes)"
fi

if [ "${DO_INSTALL}" -eq 1 ]; then
    USER_PLUGINS="${HOME}/.config/obs-studio/plugins/tiklite"
    rm -rf "${USER_PLUGINS}"
    mkdir -p "${USER_PLUGINS}/bin/64bit" "${USER_PLUGINS}/data/locale"
    cp "${PLUGIN_SO}" "${USER_PLUGINS}/bin/64bit/tiklite.so"
    cp "${ROOT_DIR}/data/locale/en-US.ini" "${USER_PLUGINS}/data/locale/en-US.ini"
    echo "Installed locally into: ${USER_PLUGINS}"

    FLATPAK_DIR="${HOME}/.var/app/com.obsproject.Studio/config/obs-studio/plugins"
    if [ -d "${HOME}/.var/app/com.obsproject.Studio" ]; then
        rm -rf "${FLATPAK_DIR}/tiklite"
        mkdir -p "${FLATPAK_DIR}/tiklite/bin/64bit" "${FLATPAK_DIR}/tiklite/data/locale"
        cp "${PLUGIN_SO}" "${FLATPAK_DIR}/tiklite/bin/64bit/tiklite.so"
        cp "${ROOT_DIR}/data/locale/en-US.ini" "${FLATPAK_DIR}/tiklite/data/locale/en-US.ini"
        echo "Installed locally into Flatpak OBS: ${FLATPAK_DIR}/tiklite"
    fi
fi

echo "=== Linux build completed cleanly ==="
