#!/usr/bin/env bash
set -euo pipefail

LLVM_SDK_DIR="${1:?Usage: validate-llvm.sh SDK_DIR [REVISION_FILE]}"
if [ "$#" -gt 1 ]; then
  cmp "$2" "${LLVM_SDK_DIR}/llvm-revision.txt"
fi

TOOLS=(llvm-config clang clang++ opt llvm-mca llvm-as llvm-dis llvm-link FileCheck)
for tool in "${TOOLS[@]}"; do
  if [ ! -x "${LLVM_SDK_DIR}/bin/${tool}" ]; then
    echo "Missing LLVM tool: ${LLVM_SDK_DIR}/bin/${tool}" >&2
    exit 1
  fi
done
if [ "$("${LLVM_SDK_DIR}/bin/llvm-config" --has-rtti)" != YES ]; then
  echo "Alive2 requires an LLVM SDK with RTTI enabled" >&2
  exit 1
fi
LLVM_CMAKE_DIR="$("${LLVM_SDK_DIR}/bin/llvm-config" --cmakedir)"
# llvm-config has no --has-eh option; use the SDK's exported build setting.
if ! grep -Eq '^set\(LLVM_ENABLE_EH (ON|TRUE|1)\)' "${LLVM_CMAKE_DIR}/LLVMConfig.cmake"; then
  echo "Alive2 requires an LLVM SDK with exception handling enabled" >&2
  exit 1
fi
case "$(uname -s)" in
  Darwin)
    # Inspect the SDK libraries too, so indirect dependencies are covered.
    LLVM_DEPENDENCIES="$(otool -L "${LLVM_SDK_DIR}/bin/opt" "${LLVM_SDK_DIR}/lib/"*.dylib)"
    ;;
  Linux)
    LLVM_DEPENDENCIES="$(ldd "${LLVM_SDK_DIR}/bin/opt")"
    ;;
  *)
    echo "Unsupported SDK platform: $(uname -s)" >&2
    exit 1
    ;;
esac
if grep 'libz3' <<< "${LLVM_DEPENDENCIES}" > /dev/null; then
  echo "LLVM already loads Z3, which can override the version linked by online.so; use the CI LLVM SDK" >&2
  exit 1
fi

# A tool may exist but still fail to load if the package omitted shared libraries.
for tool in "${TOOLS[@]}"; do
  "${LLVM_SDK_DIR}/bin/${tool}" --version > /dev/null
done
"${LLVM_SDK_DIR}/bin/llvm-config" --version
"${LLVM_SDK_DIR}/bin/clang" --version
