#!/usr/bin/env bash
set -euo pipefail

# Keep the Linux recipe unchanged so its existing cache remains reusable.
export LLVM_C_COMPILER="${LLVM_C_COMPILER:-$(xcrun --find clang)}"
export LLVM_CXX_COMPILER="${LLVM_CXX_COMPILER:-$(xcrun --find clang++)}"
export LLVM_BUILD_JOBS="${LLVM_BUILD_JOBS:-$(sysctl -n hw.ncpu)}"
bash "$(dirname "${BASH_SOURCE[0]}")/build-llvm.sh"
