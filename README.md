# Minotaur 1.0

[![Build](https://github.com/minotaur-toolkit/minotaur/actions/workflows/build.yml/badge.svg?branch=main)](https://github.com/minotaur-toolkit/minotaur/actions/workflows/build.yml)

Minotaur is a synthesizing superoptimizer for LLVM. It extracts small LLVM IR
fragments, searches for cheaper replacements, and checks their correctness using
Alive2. It supports optimization during compilation and parallel offline
synthesis through a Redis cache.

Read the [paper](https://arxiv.org/abs/2306.00229) for the design, and the
[1.0 release notes](CHANGELOG.md) for changes in this release. Minotaur is
licensed under the [MIT license](LICENSE).

## Requirements

- **Z3 5.5.0 is the only supported Z3 version.** CMake rejects other versions.
  CI and Docker build the exact commit recorded in [pinned-deps.env](pinned-deps.env).
  Build Alive2 and Minotaur against the same Z3 installation.
- LLVM 24 development sources and matching Alive2 sources. Local and Docker
  builds use the recorded [.github/llvm-revision](.github/llvm-revision) and
  [.github/alive2-revision](.github/alive2-revision) commits.
- LLVM built with RTTI, exception handling, assertions and shared libraries;
  LLVM's own Z3 integration must be disabled to avoid conflicting solver libraries.
- CMake 3.31 or newer, Ninja, re2c, Python 3, Perl, hiredis, Redis and GoogleTest.
  Z3 5.5.0 needs C++20 `<format>` support: use GCC 13+ on Linux, or Clang with
  a compatible standard library.

CI covers Ubuntu 24.04 x86-64 with GCC 13/14 and Clang 18/19, and macOS 15 Intel
with Apple Clang. The supplied LLVM SDK builds the X86 backend.

## Build with Docker

```bash
git clone --branch v1.0 https://github.com/minotaur-toolkit/minotaur.git
cd minotaur
docker build -t minotaur:1.0 .
docker run --rm -it minotaur:1.0
```

Docker builds the source in the current directory. Its default command starts
Redis and opens a shell; adding `bash` to `docker run` would replace that command.
The build is in `/home/dev/minotaur/build`, and the compiler wrappers and cache
tools are on `PATH`. Run the tests inside the container with
`ninja -C /home/dev/minotaur/build check`.

## Build from source

Clone the release as above, or check out `main` to develop against the latest
Minotaur. The commands below use fresh dependency directories under your home.

On Ubuntu 24.04:

```bash
sudo apt-get update
sudo apt-get install git gcc-13 g++-13 ninja-build re2c libhiredis-dev \
  redis-server libgtest-dev python3-venv perl
export CMAKE_C_COMPILER=gcc-13 CMAKE_CXX_COMPILER=g++-13
```

On macOS Intel, install the Xcode command-line tools and Homebrew, then:

```bash
brew install cmake ninja re2c hiredis redis googletest coreutils
export CMAKE_C_COMPILER=clang CMAKE_CXX_COMPILER=clang++
```

From the Minotaur checkout, install the CMake version used by CI and build Z3:

```bash
export MINOTAUR_DIR="$PWD"
python3 -m venv "$HOME/minotaur-tools"
"$HOME/minotaur-tools/bin/python" -m pip install cmake==3.31.10
export PATH="$HOME/minotaur-tools/bin:$PATH"

. "$MINOTAUR_DIR/pinned-deps.env"
git init "$HOME/minotaur-z3"
git -C "$HOME/minotaur-z3" fetch --depth 1 https://github.com/Z3Prover/z3.git "$MINOTAUR_Z3_REVISION"
git -C "$HOME/minotaur-z3" checkout --detach FETCH_HEAD
cmake -S "$HOME/minotaur-z3" -B "$HOME/minotaur-z3/build" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/minotaur-z3/install" \
  -DCMAKE_C_COMPILER="$CMAKE_C_COMPILER" -DCMAKE_CXX_COMPILER="$CMAKE_CXX_COMPILER" \
  -DZ3_BUILD_TEST_EXECUTABLES=OFF -DZ3_BUILD_EXECUTABLE=ON
cmake --build "$HOME/minotaur-z3/build" --target install --parallel
```

Build the same LLVM SDK used by CI. On macOS, use `build-llvm-macos.sh` in the
last command instead; it selects the Apple compiler and the host's job count.
A cold LLVM build can take several hours.

```bash
export LLVM_SOURCE_DIR="$HOME/minotaur-llvm-source"
export LLVM_INSTALL_PREFIX="$HOME/minotaur-llvm-sdk"
bash "$MINOTAUR_DIR/.github/scripts/build-llvm.sh"
```

Alternatively, [download a matching CI SDK](docs/ci.md#reuse-an-sdk-locally).
Then build Alive2 and Minotaur:

```bash
LLVM_BUILD_DIR="$HOME/minotaur-llvm-sdk" \
ALIVE2_SOURCE_DIR="$HOME/minotaur-alive2" \
ALIVE2_BUILD_DIR="$HOME/minotaur-alive2/build" \
Z3_PREFIX="$HOME/minotaur-z3/install" \
  bash "$MINOTAUR_DIR/.github/scripts/build.sh"
ninja -C "$MINOTAUR_DIR/build" check
```

The script applies the included Alive2 cache-reset patch before building. This
keeps verifier calls in one process from retaining types from an earlier LLVM
context. `check` runs the LLVM IR regressions, unit tests and constant-synthesis
checks, including an offline cache round trip against a temporary Redis server.
`ctest --test-dir build --output-on-failure` runs the unit, constant-synthesis and
cache checks. Set `TEST_NTHREADS` at CMake configure time to limit
test parallelism. The files in `tests/slice` test the slicer alone: `minotaur-slice` prints the slice of the instruction named `%root`, which is matched against the `CHECK` lines, after every function of the file has been run on random inputs to check that each slice returns the value of its root. Tests that take more than three minutes carry a `; LONG-RUNNING` line and are skipped by default; run them with `MINOTAUR_LONG_TESTS=1 ninja -C build check`.

## Use Minotaur

Start Redis before using the cache (`redis-server` on Linux, or
`brew services start redis` on macOS). The examples use localhost port 6379.
The Docker shell already has Redis running.

### A second solver

Minotaur can ask [cvc5](https://github.com/cvc5/cvc5) when Z3 gives up on a query. Pass the path of a cvc5 binary with `-minotaur-cvc5=<path>`, or set `MINOTAUR_CVC5` for `opt-minotaur.sh`. With `-minotaur-cvc5-first`, cvc5 is asked before Z3; that starts a process for every query and is meant for comparing the two. Queries that cvc5 cannot take, such as those that turn a floating-point number into its bits, stay with Z3.

### During compilation

For LLVM IR, use `opt` from the same LLVM installation used to build Minotaur:

```bash
export MINOTAUR_PLUGIN="$MINOTAUR_DIR/build/online.so"  # online.dylib on macOS
"$HOME/minotaur-llvm-sdk/bin/opt" \
  -load="$MINOTAUR_PLUGIN" -load-pass-plugin="$MINOTAUR_PLUGIN" \
  -passes=minotaur -S input.ll -o optimized.ll
```

For C and C++, use `build/minotaur-cc` and `build/minotaur-c++` as compiler
wrappers. Enable the pass with `ENABLE_MINOTAUR=ON`:

```bash
ENABLE_MINOTAUR=ON "$MINOTAUR_DIR/build/minotaur-cc" -O3 example.c -o example
```

### Offline synthesis

First extract cuts without synthesizing replacements. With the compiler wrapper:

```bash
ENABLE_MINOTAUR=ON MINOTAUR_NO_INFER=ON \
  "$MINOTAUR_DIR/build/minotaur-cc" -O3 example.c -o example
```

When calling `opt` directly, use the command-line flag:

```bash
"$HOME/minotaur-llvm-sdk/bin/opt" \
  -load="$MINOTAUR_PLUGIN" -load-pass-plugin="$MINOTAUR_PLUGIN" \
  -passes=minotaur -minotaur-no-infer -S input.ll -o extracted.ll
```

Run synthesis workers, then compile again with Minotaur enabled to apply cached
rewrites:

```bash
"$MINOTAUR_DIR/build/cache-infer" -n 8
"$MINOTAUR_DIR/build/cache-dump"
```

The cache tools use Python's standard library; no Redis Python or Perl package
is required. `cache-infer` uses GNU `timeout` (`gtimeout` from Homebrew coreutils
on macOS). Extracted cuts are marked pending; inference skips processed entries, and repeat
extraction preserves their results. Cache entries carry a schema version and
source provenance; entries from incompatible cache versions are ignored.
For a private Redis UNIX socket, set `MINOTAUR_REDIS_SOCKET` and pass `-unix` to
the cache tools; use `-minotaur-redis-socket=PATH` with `opt`.

## Development and CI

Each CI run follows the latest LLVM and Alive2 upstream commits, while Z3 stays
pinned to 5.5.0. Changing either selected upstream commit rebuilds the LLVM SDK.
See [CI and SDK reuse](docs/ci.md) for cache behavior and reproducing a run.
