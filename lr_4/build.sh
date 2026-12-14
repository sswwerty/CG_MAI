#!/bin/bash
set -e
PROJECT_DIR="$(cd "$(dirname "$0")" && pwd)"
if [[ "$(uname -s)" == Darwin && -z "${VULKAN_SDK:-}" ]]; then
    SDK_SETUP=""
    for candidate in "$HOME"/VulkanSDK/*/setup-env.sh; do
        [[ -f "$candidate" ]] && SDK_SETUP="$candidate"
    done
    if [[ -z "$SDK_SETUP" ]]; then
        echo "Vulkan SDK not found. Install it or set VULKAN_SDK." >&2
        exit 1
    fi
    source "$SDK_SETUP"
fi
ARGS=()
# Reuse existing dependencies if this lab is beside the original project.
LOCAL_DEPS="$PROJECT_DIR/../build-debug/_deps"
if [[ -d "$LOCAL_DEPS/glfw-src" && -d "$LOCAL_DEPS/imgui-src" && -d "$LOCAL_DEPS/vk-bootstrap-src" ]]; then
    ARGS+=("-DFETCHCONTENT_SOURCE_DIR_GLFW=$LOCAL_DEPS/glfw-src")
    ARGS+=("-DFETCHCONTENT_SOURCE_DIR_IMGUI=$LOCAL_DEPS/imgui-src")
    ARGS+=("-DFETCHCONTENT_SOURCE_DIR_VK-BOOTSTRAP=$LOCAL_DEPS/vk-bootstrap-src")
fi
if [[ "$(uname -s)" == Darwin ]]; then
    SDK_PATH="${LR4_MACOS_SDK:-$(xcrun --show-sdk-path)}"
    # This Mac's linker does not understand the beta 27 SDK's arm64e.x1 stubs.
    if [[ -z "${LR4_MACOS_SDK:-}" && -d /Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk ]]; then
        SDK_PATH=/Library/Developer/CommandLineTools/SDKs/MacOSX26.5.sdk
    fi
    ARGS+=("-DCMAKE_OSX_SYSROOT=$SDK_PATH")
fi
cmake -S "$PROJECT_DIR" -B "$PROJECT_DIR/build-local" -DCMAKE_BUILD_TYPE=Debug "${ARGS[@]}"
cmake --build "$PROJECT_DIR/build-local" --target lr_4 --parallel 6
