#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
LLVM_REVISION="$(cat "${ROOT_DIR}/.github/llvm-revision")"
LLVM_SOURCE_DIR="${LLVM_SOURCE_DIR:-${RUNNER_TEMP:?}/minotaur-llvm-source}"
LLVM_TOOLCHAIN_BUILD_DIR="${LLVM_TOOLCHAIN_BUILD_DIR:-${LLVM_SOURCE_DIR}/build}"
: "${LLVM_INSTALL_PREFIX:?Set LLVM_INSTALL_PREFIX to the LLVM SDK destination}"

if [[ ! "${LLVM_REVISION}" =~ ^[0-9a-f]{40}$ ]]; then
  echo "Expected a full commit SHA in .github/llvm-revision" >&2
  exit 1
fi

if [ ! -d "${LLVM_SOURCE_DIR}/.git" ]; then
  git init "${LLVM_SOURCE_DIR}"
fi
if [ "$(git -C "${LLVM_SOURCE_DIR}" rev-parse HEAD 2>/dev/null || true)" != "${LLVM_REVISION}" ]; then
  git -C "${LLVM_SOURCE_DIR}" fetch --depth=1 https://github.com/llvm/llvm-project.git "${LLVM_REVISION}"
  git -C "${LLVM_SOURCE_DIR}" checkout --detach FETCH_HEAD
fi

# Install a complete SDK so its headers, libraries and plugin hosts travel together.
cmake -S "${LLVM_SOURCE_DIR}/llvm" -B "${LLVM_TOOLCHAIN_BUILD_DIR}" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER="${LLVM_C_COMPILER:-gcc-13}" \
  -DCMAKE_CXX_COMPILER="${LLVM_CXX_COMPILER:-g++-13}" \
  -DCMAKE_INSTALL_PREFIX="${LLVM_INSTALL_PREFIX}" \
  -DLLVM_ENABLE_PROJECTS=clang -DCLANG_ENABLE_CIR=OFF \
  -DLLVM_TARGETS_TO_BUILD=X86 \
  -DLLVM_ENABLE_RTTI=ON -DLLVM_ENABLE_EH=ON \
  -DLLVM_ENABLE_ASSERTIONS=ON -DBUILD_SHARED_LIBS=ON \
  -DLLVM_ENABLE_Z3_SOLVER=OFF \
  -DLLVM_INCLUDE_TESTS=ON -DLLVM_BUILD_TESTS=OFF -DLLVM_INSTALL_UTILS=ON \
  -DLLVM_PARALLEL_LINK_JOBS=1 \
  -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_DOCS=OFF \
  -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_LIBXML2=OFF \
  -DLLVM_ENABLE_CURL=OFF -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF \
  '-DLLVM_DISTRIBUTION_COMPONENTS=clang;clang-resource-headers;clang-libraries;opt;llvm-mca;llvm-as;llvm-dis;llvm-config;llvm-link;FileCheck;llvm-headers;cmake-exports;llvm-libraries'
cmake --build "${LLVM_TOOLCHAIN_BUILD_DIR}" --parallel "${LLVM_BUILD_JOBS:-$(nproc)}" \
  --target install-distribution-stripped
printf '%s\n' "${LLVM_REVISION}" > "${LLVM_INSTALL_PREFIX}/llvm-revision.txt"
