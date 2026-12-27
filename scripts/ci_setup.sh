#!/bin/sh
# Prepares an Ubuntu 24.04 GitHub runner: packages, EDK2 in ~/edk2 and the
# C/C++ headers that scripts/buildenv.sh expects in ~/osbook/devenv.
set -eu
sudo apt-get update
sudo apt-get install -y build-essential clang-14 lld-14 llvm-14 nasm uuid-dev \
    python3 git curl xz-utils dosfstools mtools xorriso
echo /usr/lib/llvm-14/bin >>"$GITHUB_PATH"

if [ ! -d "$HOME/edk2/.git" ]; then
    git clone --depth 1 --branch edk2-stable202208 \
        https://github.com/tianocore/edk2.git "$HOME/edk2"
    git -C "$HOME/edk2" submodule update --init --depth 1 \
        BaseTools/Source/C/BrotliCompress/brotli
    make -C "$HOME/edk2/BaseTools/Source/C"
fi

mkdir -p "$HOME/osbook/devenv" devenv
curl -fsSLo /tmp/x86_64-elf.tar.gz \
    https://github.com/uchan-nos/mikanos-build/releases/download/v2.0/x86_64-elf.tar.gz
echo "96915c7c8c88a7635a4e2138e96a84f92b49ebe755cf3c814d74e4b90b3ee2e2  /tmp/x86_64-elf.tar.gz" | sha256sum -c
tar -xzf /tmp/x86_64-elf.tar.gz -C "$HOME/osbook/devenv"
cp scripts/buildenv.sh devenv/buildenv.sh
