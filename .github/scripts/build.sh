#!/usr/bin/env bash

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${MINOTAUR_BUILD_DIR:-${ROOT_DIR}/build}"

: "${CMAKE_BUILD_TYPE:=Release}"
: "${CMAKE_C_COMPILER:=cc}"
: "${CMAKE_CXX_COMPILER:=c++}"

Z3_PREFIX="${Z3_PREFIX-}"

ALIVE2_SOURCE_DIR_DEFAULT="$HOME/alive2"
ALIVE2_BUILD_DIR_DEFAULT="$ALIVE2_SOURCE_DIR_DEFAULT/build"

LLVM_BUILD_DIR="${LLVM_BUILD_DIR:-$HOME/llvm/build}"
ALIVE2_SOURCE_DIR="${ALIVE2_SOURCE_DIR:-$ALIVE2_SOURCE_DIR_DEFAULT}"
ALIVE2_BUILD_DIR="${ALIVE2_BUILD_DIR:-$ALIVE2_BUILD_DIR_DEFAULT}"
ALIVE2_REVISION="$(cat "${ROOT_DIR}/.github/alive2-revision")"

JOBS=4
if command -v nproc >/dev/null 2>&1; then
  JOBS="$(nproc)"
elif command -v sysctl >/dev/null 2>&1; then
  JOBS="$(sysctl -n hw.ncpu || echo 4)"
fi

echo "Using ${JOBS} parallel build jobs"
echo "CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}"
echo "CMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
echo "CMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
echo "Z3_PREFIX=${Z3_PREFIX:-<system/default>}"

echo "=== Using prebuilt LLVM at ${LLVM_BUILD_DIR} ==="
for tool in llvm-config clang clang++ opt llvm-mca llvm-as llvm-dis llvm-link FileCheck; do
  if [ ! -x "${LLVM_BUILD_DIR}/bin/${tool}" ]; then
    echo "Missing LLVM tool: ${LLVM_BUILD_DIR}/bin/${tool}" >&2
    exit 1
  fi
done
if [ "$("${LLVM_BUILD_DIR}/bin/llvm-config" --has-rtti)" != YES ]; then
  echo "Alive2 requires an LLVM SDK with RTTI enabled" >&2
  exit 1
fi
LLVM_CMAKE_DIR="$("${LLVM_BUILD_DIR}/bin/llvm-config" --cmakedir)"
# llvm-config has no --has-eh option; check the SDK's exported build setting.
if ! grep -Eq '^set\(LLVM_ENABLE_EH (ON|TRUE|1)\)' "${LLVM_CMAKE_DIR}/LLVMConfig.cmake"; then
  echo "Alive2 requires an LLVM SDK with exception handling enabled" >&2
  exit 1
fi
if ldd "${LLVM_BUILD_DIR}/bin/opt" | grep 'libz3' > /dev/null; then
  echo "LLVM already loads Z3, which can override the version linked by online.so; use the CI LLVM SDK" >&2
  exit 1
fi
"${LLVM_BUILD_DIR}/bin/llvm-config" --version

echo "=== Ensuring Alive2 is built at ${ALIVE2_BUILD_DIR} ==="
if [[ ! "${ALIVE2_REVISION}" =~ ^[0-9a-f]{40}$ ]]; then
  echo "Expected a full commit SHA in .github/alive2-revision" >&2
  exit 1
fi
if [ ! -d "${ALIVE2_SOURCE_DIR}/.git" ]; then
  git init "${ALIVE2_SOURCE_DIR}"
fi
if [ "$(git -C "${ALIVE2_SOURCE_DIR}" rev-parse HEAD 2>/dev/null || true)" != "${ALIVE2_REVISION}" ]; then
  git -C "${ALIVE2_SOURCE_DIR}" fetch --depth=1 https://github.com/alivetoolkit/alive2.git "${ALIVE2_REVISION}"
  git -C "${ALIVE2_SOURCE_DIR}" checkout --detach FETCH_HEAD
fi

mkdir -p "${ALIVE2_BUILD_DIR}"
cd "${ALIVE2_BUILD_DIR}"

ALIVE2_CMAKE_ARGS=(
  -G Ninja
  -DLLVM_DIR="${LLVM_CMAKE_DIR}"
  -DCMAKE_BUILD_TYPE=RelWithDebInfo
  -DBUILD_TV=1
  -DCMAKE_C_COMPILER="${CMAKE_C_COMPILER}"
  -DCMAKE_CXX_COMPILER="${CMAKE_CXX_COMPILER}"
)

# GCC 14 has false positive -Warray-bounds warnings with std::string
if [[ "${CMAKE_CXX_COMPILER}" == *"g++-14"* ]]; then
  ALIVE2_CMAKE_ARGS+=("-DCMAKE_CXX_FLAGS=-Wno-array-bounds")
fi

if [ "${Z3_PREFIX}" != "" ]; then
  # Help Alive2 find libz3 + headers from a non-system install.
  ALIVE2_CMAKE_ARGS+=("-DCMAKE_PREFIX_PATH=${Z3_PREFIX}")
fi

cmake "${ALIVE2_CMAKE_ARGS[@]}" \
  "${ALIVE2_SOURCE_DIR}"
ninja -j"${JOBS}"

echo "=== Configuring and building Minotaur in ${BUILD_DIR} ==="
mkdir -p "${BUILD_DIR}"
cd "${BUILD_DIR}"

CMAKE_ARGS=(
  -G Ninja
  -DALIVE2_SOURCE_DIR="${ALIVE2_SOURCE_DIR}"
  -DALIVE2_BUILD_DIR="${ALIVE2_BUILD_DIR}"
  -DCMAKE_PREFIX_PATH="${LLVM_BUILD_DIR}"
  -DCMAKE_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
  -DCMAKE_C_COMPILER="${CMAKE_C_COMPILER}"
  -DCMAKE_CXX_COMPILER="${CMAKE_CXX_COMPILER}"
)

if [ "${Z3_PREFIX}" != "" ]; then
  # Ensure Minotaur finds the same Z3 we built for CI.
  CMAKE_ARGS+=("-DCMAKE_PREFIX_PATH=${LLVM_BUILD_DIR};${Z3_PREFIX}")
fi

if [ "${CMAKE_CXX_FLAGS-}" != "" ]; then
  CMAKE_ARGS+=("-DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}")
fi

cmake "${CMAKE_ARGS[@]}" "${ROOT_DIR}"
ninja -j"${JOBS}"

echo "=== Build completed successfully ==="


