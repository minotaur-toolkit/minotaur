#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ALIVE2_SOURCE_DIR="${1:?Supply the Alive2 source directory}"
PATCH="${ROOT_DIR}/.github/patches/alive2-reset-llvm-utils-cache.patch"

if git -C "${ALIVE2_SOURCE_DIR}" apply --reverse --check "${PATCH}" 2>/dev/null; then
  echo "Alive2 cache reset patch already present"
else
  git -C "${ALIVE2_SOURCE_DIR}" apply --check "${PATCH}"
  git -C "${ALIVE2_SOURCE_DIR}" apply "${PATCH}"
fi
