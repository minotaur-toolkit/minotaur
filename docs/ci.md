# CI and LLVM SDK reuse


Each Build and Docker workflow run resolves the latest LLVM `main` and Alive2
`master` commits through `.github/workflows/dependency-revisions.yml`. All jobs
within that run use those exact SHAs, including both Linux and macOS in Build.
The revisions appear in the job summaries and the SDK artifact manifest, so a
failure can be reproduced even after upstream advances. Upstream changes are
picked up on the next push or pull-request run; there is no scheduled poll.

The reusable `.github/workflows/llvm-sdk.yml` workflow restores an installed LLVM
SDK from the Actions cache and builds it only on a cache miss. It validates the
SDK and uploads a platform-specific artifact containing a tar archive, SHA256
checksum, LLVM/Clang licenses and source/cache provenance. Artifacts are retained
for 30 days. Ubuntu 24.04 GCC 13/14 and Clang 18/19 jobs share
`llvm-sdk-ubuntu-24.04-X64`; the macOS 15 Intel Clang job uses
`llvm-sdk-macos-15-intel-X64`. Each platform has a separate cache and builds LLVM
only on a cache miss, with RTTI and exceptions enabled on both platforms.
Each platform uses `.github/workflows/build-platform.yml` to prepare its SDK
and then build its compiler matrix independently. Linux can start its builds
while the first macOS SDK is still compiling. The macOS SDK job allows up to six
hours for a cold build; later runs restore its cache.
Consumers verify the archive before building Z3 5.5.0, Alive2 and Minotaur.
The separate Docker workflow resolves its own upstream pair, builds LLVM in `Dockerfile`, and builds the checked-out Minotaur source. Both
revision files are copied before its LLVM build layer, so changing either also
invalidates Docker's LLVM cache.

Another workflow in this repository can reuse the preparation job:

```yaml
jobs:
  llvm:
    uses: ./.github/workflows/llvm-sdk.yml
    with:
      runner: ubuntu-24.04 # or macos-15-intel
```

Dependent jobs can download its `needs.llvm.outputs.artifact-name` using
`actions/download-artifact@v4`; see `build-platform.yml` for checksum and
extraction steps. Avoid a shared matrix job for platform SDKs:
its output names only one artifact and all dependent builds wait for every
platform.
The cache is an optimization: an eviction causes a rebuild, while the
artifact lets every job in a run consume the exact package that was validated.

The checked-in `.github/llvm-revision` and `.github/alive2-revision` files provide
defaults for local builds. CI replaces them in each checkout with its resolved
upstream pair. Both selected revisions are part of the LLVM SDK cache key:
changing either LLVM or Alive2 rebuilds LLVM, while an unchanged pair reuses the
cache. Changing `.github/scripts/build-llvm.sh` also creates a new key. The macOS
key additionally includes `.github/scripts/build-llvm-macos.sh`, which selects
the Apple compiler and parallel build count. The SDK includes RTTI,
exceptions, headers, shared libraries and the LLVM
tools, with LLVM's own Z3 integration disabled. Both RTTI and exception handling
are checked before the SDK is used, as required by Alive2's translation validation.
The official LLVM 23.1.7 Linux X64 binary archive has both disabled, so it cannot
replace this SDK without rebuilding LLVM.

Do not substitute an LLVM package that loads a different Z3. The tested
apt.llvm.org LLVM 24 package has exception handling disabled and loads Ubuntu's
Z3 4.8.12 before `online.so`; its symbols then override the Z3 5.5.0 library linked by
Minotaur. The shared `.github/scripts/validate-llvm.sh` check rejects such
installations and checks that every required tool can run.

## Reuse an SDK locally

To reuse a CI SDK locally on Ubuntu 24.04 x86_64, choose a run whose SDK preparation
job succeeded and replace `RUN_ID` below. On macOS 15 Intel, use the artifact name
`llvm-sdk-macos-15-intel-X64` instead. Extract into an empty installation
directory; the archive preserves executable permissions and library symlinks.
Use the artifact manifest's revisions to select the matching Alive2 commit.
The standalone LLVM SDK workflow also accepts both exact revision inputs when
manually reproducing an earlier run; leaving both blank resolves upstream.

```bash
gh run download RUN_ID --repo minotaur-toolkit/minotaur \
  --name llvm-sdk-ubuntu-24.04-X64 --dir llvm-sdk-download
(cd llvm-sdk-download && shasum -a 256 --check llvm-sdk.tar.gz.sha256)
LLVM_REVISION="$(sed -n 's/^llvm_revision=//p' llvm-sdk-download/llvm-sdk-manifest.txt)"
ALIVE2_REVISION="$(sed -n 's/^alive2_revision=//p' llvm-sdk-download/llvm-sdk-manifest.txt)"
: "${LLVM_REVISION:?Missing LLVM revision}" "${ALIVE2_REVISION:?Missing Alive2 revision}"
LLVM_SDK_DIR="$HOME/.local/opt/minotaur-llvm-${LLVM_REVISION}"
mkdir -p "$HOME/.local/opt"
mkdir "$LLVM_SDK_DIR"
tar -xzf llvm-sdk-download/llvm-sdk.tar.gz -C "$LLVM_SDK_DIR"
printf '%s\n' "$LLVM_REVISION" > llvm-sdk-download/llvm-revision
bash .github/scripts/validate-llvm.sh "$LLVM_SDK_DIR" llvm-sdk-download/llvm-revision
ALIVE2_REVISION="$ALIVE2_REVISION" LLVM_BUILD_DIR="$LLVM_SDK_DIR" Z3_PREFIX="$HOME/minotaur-z3/install" \
  bash .github/scripts/build.sh
```

Z3 5.5.0, Alive2's build dependencies and a C++ compiler are still required locally;
they are not included in the LLVM SDK.

