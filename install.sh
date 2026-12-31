#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${ROOT_DIR}/build"
PREFIX="${PREFIX:-$HOME/.local}"

echo "==> Configuring PureClone (Release, Ninja)..."
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${PREFIX}"

echo "==> Building PureClone..."
cmake --build "${BUILD_DIR}"

echo "==> Running automated test suite..."
ctest --test-dir "${BUILD_DIR}" --output-on-failure

echo "==> Installing to ${PREFIX}..."
cmake --install "${BUILD_DIR}"

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "${PREFIX}/share/applications" 2>/dev/null || true
fi
if command -v update-mime-database >/dev/null 2>&1; then
    update-mime-database "${PREFIX}/share/mime" 2>/dev/null || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t "${PREFIX}/share/icons/hicolor" 2>/dev/null || true
fi

echo ""
echo "Installed PureClone to ${PREFIX}/bin/pureclone"
echo "Optional Niri window rules & click-through keybind: ${ROOT_DIR}/packaging/niri-rules.kdl"
