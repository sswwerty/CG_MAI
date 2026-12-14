#!/bin/bash
set -e
PROJECT_DIR="$(cd "$(dirname "$0")" && pwd)"
bash "$PROJECT_DIR/build.sh"
if [[ "$(uname -s)" == Darwin && -z "${VULKAN_SDK:-}" ]]; then
    for candidate in "$HOME"/VulkanSDK/*/setup-env.sh; do
        [[ -f "$candidate" ]] && SDK_SETUP="$candidate"
    done
    source "$SDK_SETUP"
fi
cd "$PROJECT_DIR"
if [[ "$(uname -s)" == Darwin ]]; then
    exec "$PROJECT_DIR/build-local/app/lr_4.app/Contents/MacOS/lr_4" "$@"
fi
exec "$PROJECT_DIR/build-local/app/lr_4" "$@"
