#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

# Resolve upstream only once per workflow. Dependent jobs receive both SHAs
# explicitly, so a moving branch cannot change their dependency versions.
if [[ -z "${LLVM_REVISION-}" && -z "${ALIVE2_REVISION-}" ]]; then
  LLVM_REVISION="$(git ls-remote --exit-code https://github.com/llvm/llvm-project.git refs/heads/main | cut -f1)"
  ALIVE2_REVISION="$(git ls-remote --exit-code https://github.com/AliveToolkit/alive2.git refs/heads/master | cut -f1)"
fi

# Validate both before replacing either file; a failed lookup must not leave a
# partially updated pair or silently fall back to an older revision.
if [[ ! "${LLVM_REVISION-}" =~ ^[0-9a-f]{40}$ ||
      ! "${ALIVE2_REVISION-}" =~ ^[0-9a-f]{40}$ ]]; then
  echo "Expected both LLVM_REVISION and ALIVE2_REVISION as full commit SHAs" >&2
  exit 1
fi

printf '%s\n' "${LLVM_REVISION}" > "${ROOT_DIR}/.github/llvm-revision"
printf '%s\n' "${ALIVE2_REVISION}" > "${ROOT_DIR}/.github/alive2-revision"
printf 'LLVM revision: %s\nAlive2 revision: %s\n' "${LLVM_REVISION}" "${ALIVE2_REVISION}"

if [[ -n "${GITHUB_OUTPUT-}" ]]; then
  printf 'llvm-revision=%s\nalive2-revision=%s\n' \
    "${LLVM_REVISION}" "${ALIVE2_REVISION}" >> "${GITHUB_OUTPUT}"
fi
if [[ -n "${GITHUB_STEP_SUMMARY-}" ]]; then
  {
    printf '### Dependency revisions\n\n'
    printf -- '- LLVM: [%s](https://github.com/llvm/llvm-project/commit/%s)\n' "${LLVM_REVISION}" "${LLVM_REVISION}"
    printf -- '- Alive2: [%s](https://github.com/AliveToolkit/alive2/commit/%s)\n' "${ALIVE2_REVISION}" "${ALIVE2_REVISION}"
  } >> "${GITHUB_STEP_SUMMARY}"
fi
