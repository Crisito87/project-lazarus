#!/usr/bin/env bash
# Runs INSIDE the container (via env/lz-docker.sh). Builds the pinned ps3toolchain (binutils/GCC/newlib for
# PPU and SPU, no gdb, no ps3libraries) and the pinned PSL1GHT into /opt/ps3dev (= ARQUIVOS).
set -euo pipefail
cd /work
TC_COMMIT=de85d7d5d11dc0a99d823ece3d440eea46c34d0f
PSL_COMMIT=48476fcde9e1baee0ac67382e7e172b5976f8934
for pair in "ps3toolchain $TC_COMMIT" "PSL1GHT $PSL_COMMIT"; do
  set -- $pair
  [ -d "src/$1" ] || { echo "missing /work/src/$1 (copy it from third_party first)"; exit 1; }
  got=$(git -C "src/$1" rev-parse HEAD); [ "$got" = "$2" ] || { echo "$1 is at $got, expected $2"; exit 1; }
done
cd src/ps3toolchain
# 001 binutils-PPU, 002 gcc/newlib-PPU, 004 symlinks, 005 binutils-SPU, 006 gcc/newlib-SPU
BUILD_PS3TOOLCHAIN_ONLY=1 ./toolchain.sh 1 2 4 5 6
cd /work/src/PSL1GHT
make install-ctrl && make && make install
echo "TOOLCHAIN_BUILD_OK"
