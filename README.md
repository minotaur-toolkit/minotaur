# Minotaur: a Synthesizing Superoptimizer for LLVM

[![Build](https://github.com/minotaur-toolkit/minotaur/actions/workflows/build.yml/badge.svg)](https://github.com/minotaur-toolkit/minotaur/actions/workflows/build.yml)

A description of how Minotaur works can be found in
https://arxiv.org/abs/2306.00229.

## Build Minotaur using Docker

To build the docker container, use

    docker build -t minotaur-dev -f Dockerfile .

To run the container, use

    docker run -it minotaur-dev bash

## Build Minotaur from source code

Building against current LLVM requires CMake 3.31 or newer. Z3 5.5.0 requires
a C++20 standard library with `<format>` support; on Linux, use GCC 13 or newer
(or Clang with a compatible standard library). Ubuntu 24.04 provides GCC 13.

Minotaur requires `cmake`, `ninja-build`, `gcc-13`, `g++-13`,
`redis`, `redis-server`, `libhiredis-dev`, `libbsd-resource-perl`,
`libredis-perl`, `libgtest-dev` and `re2c` as dependencies. Minotaur/Alive2
also require Z3; we recommend building Z3 from source at tag `z3-5.5.0`. On
Ubuntu/Debian, use

    sudo apt-get install cmake ninja-build gcc-13 g++-13 redis redis-server libhiredis-dev libbsd-resource-perl libredis-perl re2c libgtest-dev python3-venv

or on mac, use

    brew install cmake re2c hiredis redis

to install dependencies.

If the packaged CMake is older than 3.31 (as on Ubuntu 24.04), install the
version used by CI and put it on your `PATH`:

    python3 -m venv $HOME/minotaur-tools
    $HOME/minotaur-tools/bin/python -m pip install cmake==3.31.10
    export PATH="$HOME/minotaur-tools/bin:$PATH"

Build and install Z3 from source (tag `z3-5.5.0`).

    git clone --depth 1 --branch z3-5.5.0 https://github.com/Z3Prover/z3.git $HOME/z3
    cmake -S $HOME/z3 -B $HOME/z3/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=$HOME/z3/install -DZ3_BUILD_TEST_EXECUTABLES=OFF -DZ3_BUILD_EXECUTABLE=ON
    cmake --build $HOME/z3/build --target install

Clone Minotaur repository with

    git clone git@github.com:minotaur-toolkit/minotaur $HOME/minotaur

The Alive2 requires a LLVM compiled with RTTI and exceptions enabled,
use the following command to fetch and build LLVM.

    git clone --depth=1 git@github.com:llvm/llvm-project $HOME/llvm
    cd $HOME/llvm && git apply $HOME/minotaur/llvm-main-minotaur.patch
    mkdir $HOME/llvm/build && cd $HOME/llvm/build
    cmake -GNinja -DLLVM_ENABLE_RTTI=ON -DLLVM_ENABLE_EH=ON -DBUILD_SHARED_LIBS=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo -DLLVM_TARGETS_TO_BUILD="X86;AArch64;RISCV" -DLLVM_ENABLE_ASSERTIONS=ON -DLLVM_ENABLE_PROJECTS="llvm;clang" ../llvm
    ninja

To fetch and build the Alive2, use

    git clone --depth=1 git@github.com:alivetoolkit/alive2.git $HOME/alive2
    mkdir $HOME/alive2/build && cd $HOME/alive2/build
    cmake -GNinja -DLLVM_DIR=$HOME/llvm/build/lib/cmake/llvm -DBUILD_TV=1 -DCMAKE_EXPORT_COMPILE_COMMANDS=1 -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_PREFIX_PATH=$HOME/z3/install ..
    ninja

To build Minotaur, use

    mkdir $HOME/minotaur/build && cd $HOME/minotaur/build
    cmake .. -DALIVE2_SOURCE_DIR=$HOME/alive2 -DALIVE2_BUILD_DIR=$HOME/alive2/build -DCMAKE_PREFIX_PATH="$HOME/llvm/build;$HOME/z3/install" -DCMAKE_EXPORT_COMPILE_COMMANDS=1 -DCMAKE_BUILD_TYPE=RelWithDebInfo -G Ninja
    ninja

To run the test suite, use

    ninja check

### LLVM in CI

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
Consumers verify the archive before building Z3 5.5, Alive2 and Minotaur.
The separate Docker workflow resolves its own upstream pair, builds the patched
LLVM in `Dockerfile`, and builds the exact Minotaur commit under test. Both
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
Z3 4.8.12 before `online.so`; its symbols then override the Z3 5.5 library linked by
Minotaur. The shared `.github/scripts/validate-llvm.sh` check rejects such
installations and checks that every required tool can run.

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
ALIVE2_REVISION="$ALIVE2_REVISION" LLVM_BUILD_DIR="$LLVM_SDK_DIR" Z3_PREFIX="$HOME/z3/install" \
  bash .github/scripts/build.sh
```

Z3 5.5, Alive2's build dependencies and a C++ compiler are still required locally;
they are not included in the LLVM SDK.

## Use Minotaur

Minotaur can be invoked in two ways, it can be invoked online (during
compilation), but also offline, in a mode where Minotaur extracts cuts
into the redis cache but does not perform synthesis. In offline mode,
a separate program called `cache-infer` retrieves cuts from the cache,
runs synthesis on them, and stores any optimizations that it discovers
back into the cache. Unlike the online mode, which runs synthesis
tasks one after the other, offline mode can run all synthesis jobs in
parallel.


### Online mode

To run the Minotaur on llvm IR files in online mode, use the following
command

    $HOME/llvm/build/bin/opt -load=$HOME/minotaur/build/online.so -load-pass-plugin=$HOME/minotaur/build/online.so -passes="minotaur" <LLVM bitcode>

For C/C++ programs, we have a drop-in replacement of C/C++ compiler.
Users can call `minotaur-cc` or `minotaur-c++` in the `build`
directory to compile C/C++ programs. Minotaur pass is disabled by
default; the pass can be enabled by setting environment variable
`ENABLE_MINOTAUR`.

    export ENABLE_MINOTAUR=ON
    $HOME/minotaur/build/minotaur-cc <c source> [clang options]

### Offline mode

#### Extract cuts from source

To extract cuts, one can just set the environment variable
`MINOTAUR_NO_INFER` and run the same command as above.

For a single LLVM IR source,

    MINOTAUR_NO_INFER=ON $HOME/llvm/build/bin/opt -load=$HOME/minotaur/build/online.so -load-pass-plugin=$HOME/minotaur/build/online.so -passes="minotaur" <LLVM bitcode>

For a single C/C++ source,

    ENABLE_MINOTAUR=ON MINOTAUR_NO_INFER=ON $HOME/minotaur/build/minotaur-cc <c source> [clang options]

For a C/C++ project, simply set CC and CXX to `minotaur-cc` and `minotaur-c++`, and run `configure` as usual. Set `ENABLE_MINOTAUR` and `MINOTAUR_NO_INFER` to `ON` for `make`.

    CC=$HOME/minotaur/build/minotaur-cc CXX=$HOME/minotaur/build/minotaur-c++ ./configure
    ENABLE_MINOTAUR=ON MINOTAUR_NO_INFER=ON make

#### Run synthesis on cuts

Run the `cache-infer` program to retrieve cuts from the cache and run
synthesis on them.

    $HOME/minotaur/build/cache-infer

After running `cache-infer`, the cache will be populated with the
optimizations that Minotaur discovered. User can run the `opt`,
`minotaur-cc`, `minotaur-c++` or `make`  again, to compile the program
with the synthesized optimizations.

### Dump synthesized results from cache

To dump synthesized results from cache, use `cache-dump`.

    $HOME/minotaur/build/cache-dump
