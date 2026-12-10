FROM ubuntu:24.04

# Install base and project-specific dependencies in a single layer.
RUN apt-get update -qq && \
    apt-get install -y --no-install-recommends \
      ca-certificates \
      build-essential \
      git \
      libgtest-dev \
      libhiredis-dev \
      ninja-build \
      python3 \
      python3-venv \
      re2c \
      redis-server \
      sudo \
    && rm -rf /var/lib/apt/lists/*

# Current LLVM requires a newer CMake than Ubuntu 24.04 packages.
RUN python3 -m venv /opt/cmake && \
    /opt/cmake/bin/python -m pip install --no-cache-dir cmake==3.31.10
ENV PATH="/opt/cmake/bin:${PATH}"

# Z3 5.5.0 is the only supported solver; share the exact pin with CI.
COPY pinned-deps.env /tmp/pinned-deps.env
RUN . /tmp/pinned-deps.env && \
    git init /tmp/z3 && \
    git -C /tmp/z3 fetch --depth 1 https://github.com/Z3Prover/z3.git "${MINOTAUR_Z3_REVISION}" && \
    git -C /tmp/z3 checkout --detach FETCH_HEAD && \
    test "$(git -C /tmp/z3 rev-parse HEAD)" = "${MINOTAUR_Z3_REVISION}" && \
    cmake -S /tmp/z3 -B /tmp/z3/build -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/usr/local \
      -DZ3_BUILD_TEST_EXECUTABLES=OFF \
      -DZ3_BUILD_EXECUTABLE=OFF && \
    cmake --build /tmp/z3/build --target install && \
    rm -rf /tmp/z3

# Create a non-root user.
RUN groupadd -r dev && useradd -m -r -g dev -s /bin/bash dev && \
    echo 'dev ALL=(ALL) NOPASSWD:ALL' > /etc/sudoers.d/dev && \
    chmod 0440 /etc/sudoers.d/dev && \
    mkdir -p /workspace && chown dev:dev /workspace

USER dev
ENV HOME=/home/dev
WORKDIR $HOME

# Build LLVM with RTTI and EH enabled (required by Alive2).
COPY .github/llvm-revision .github/alive2-revision /tmp/
RUN git init $HOME/llvm && \
    git -C $HOME/llvm fetch --depth=1 https://github.com/llvm/llvm-project.git "$(cat /tmp/llvm-revision)" && \
    git -C $HOME/llvm checkout --detach FETCH_HEAD
RUN cmake -G Ninja -B $HOME/llvm/build \
      -DLLVM_ENABLE_RTTI=ON -DLLVM_ENABLE_EH=ON \
      -DBUILD_SHARED_LIBS=ON -DCMAKE_BUILD_TYPE=Release \
      -DLLVM_TARGETS_TO_BUILD=X86 \
      -DLLVM_ENABLE_ASSERTIONS=ON \
      -DLLVM_ENABLE_PROJECTS="llvm;clang" -DCLANG_ENABLE_CIR=OFF \
      -DLLVM_ENABLE_Z3_SOLVER=OFF \
      $HOME/llvm/llvm && \
    ninja -C $HOME/llvm/build

# Build Alive2 from this workflow run's selected revision.
COPY .github/patches/alive2-reset-llvm-utils-cache.patch /tmp/minotaur-build/.github/patches/alive2-reset-llvm-utils-cache.patch
COPY .github/scripts/patch-alive2.sh /tmp/minotaur-build/.github/scripts/patch-alive2.sh
RUN git init $HOME/alive2 && \
    git -C $HOME/alive2 fetch --depth=1 https://github.com/alivetoolkit/alive2.git "$(cat /tmp/alive2-revision)" && \
    git -C $HOME/alive2 checkout --detach FETCH_HEAD && \
    bash /tmp/minotaur-build/.github/scripts/patch-alive2.sh $HOME/alive2 && \
    cmake -G Ninja -B $HOME/alive2/build \
      -DLLVM_DIR=$HOME/llvm/build/lib/cmake/llvm \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TV=1 \
      $HOME/alive2 && \
    ninja -C $HOME/alive2/build

# Build the checked-out source, including source archives and pull requests.
COPY --chown=dev:dev . $HOME/minotaur
RUN cmake -G Ninja -S $HOME/minotaur -B $HOME/minotaur/build \
      -DALIVE2_SOURCE_DIR=$HOME/alive2 \
      -DALIVE2_BUILD_DIR=$HOME/alive2/build \
      -DCMAKE_PREFIX_PATH=$HOME/llvm/build \
      -DCMAKE_EXPORT_COMPILE_COMMANDS=1 \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo && \
    ninja -C $HOME/minotaur/build

ENV PATH=/home/dev/minotaur/build:/home/dev/alive2/build:/home/dev/llvm/build/bin:${PATH}

CMD ["bash", "-lc", \
     "redis-server --save '' --appendonly no --dir /tmp --daemonize yes && exec bash"]
