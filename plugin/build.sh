#!/usr/bin/env bash
# Build plugin/build/Release/truekeys_ui_bridge.asi.
#
# Uses the VISE 0.6.2 SDK headers (C ABI 1.7) so the .asi loads in VISE 0.6.2
# and in newer 0.7.x hosts. The SDK zip is downloaded once into plugin/.sdk/
# (gitignored). Needs Git Bash, curl, unzip, CMake 3.24+ and Visual Studio 2022
# with the C++ workload and a Windows SDK.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$here"

SDK_VERSION="0.6.2"
SDK_DIR="$here/.sdk/sdk"
SDK_URL="https://github.com/letilav0/VISE/releases/download/v${SDK_VERSION}/VISE-Developer-SDK-${SDK_VERSION}-windows-x64.zip"

if [ ! -f "$SDK_DIR/include/vise.hpp" ]; then
    echo "Downloading VISE $SDK_VERSION SDK headers..."
    rm -rf "$SDK_DIR"
    tmp="$(mktemp -d)"
    trap 'rm -rf "$tmp"' EXIT
    curl -fsSL -o "$tmp/sdk.zip" "$SDK_URL"
    unzip -q -o "$tmp/sdk.zip" -d "$tmp/x"
    hpp="$(find "$tmp/x" -type f -name vise.hpp | head -1)"
    if [ -z "$hpp" ]; then
        echo "vise.hpp not found in the SDK zip" >&2
        exit 1
    fi
    pkg_root="$(dirname "$(dirname "$hpp")")"
    mkdir -p "$SDK_DIR"
    cp -R "$pkg_root/." "$SDK_DIR/"
fi

if command -v cygpath >/dev/null 2>&1; then
    sdk_arg="$(cygpath -m "$SDK_DIR/include")"
    src_arg="$(cygpath -m "$here")"
    build_arg="$(cygpath -m "$here/build")"
else
    sdk_arg="$SDK_DIR/include"
    src_arg="$here"
    build_arg="$here/build"
fi

cmake -S "$src_arg" -B "$build_arg" -G "Visual Studio 17 2022" -A x64 \
    -DVISE_SDK_INCLUDE_DIR="$sdk_arg"
cmake --build "$build_arg" --config Release

out="$here/build/Release/truekeys_ui_bridge.asi"
if [ ! -f "$out" ]; then
    echo "Build finished but $out is missing" >&2
    exit 1
fi
echo "Built: $out"
