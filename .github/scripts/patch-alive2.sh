#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ALIVE2_SOURCE_DIR="${1:?Supply the Alive2 source directory}"

# Minotaur's changes to Alive2: the reset of its LLVM type cache, and cvc5 as
# a second solver.
for NAME in alive2-reset-llvm-utils-cache alive2-cvc5; do
  PATCH="${ROOT_DIR}/.github/patches/${NAME}.patch"
  if git -C "${ALIVE2_SOURCE_DIR}" apply --reverse --check "${PATCH}" 2>/dev/null; then
    echo "Alive2 patch ${NAME} already present"
  else
    git -C "${ALIVE2_SOURCE_DIR}" apply --check "${PATCH}"
    git -C "${ALIVE2_SOURCE_DIR}" apply "${PATCH}"
  fi
done
