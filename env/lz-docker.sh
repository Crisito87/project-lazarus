#!/usr/bin/env bash
# Run a command inside the Lazarus build container, unprivileged.
#   LZ_BUILD=/path/to/a/build/area env/lz-docker.sh <command...>
# Mounts: $LZ_BUILD -> /work (rw), $LZ_BUILD/ps3dev -> /opt/ps3dev (rw), the repo root -> /project (rw).
# LZ_BUILD should point at a filesystem with several GiB free for the toolchain and build trees;
# it does not need to be the same filesystem as the repository itself.
set -euo pipefail
LZ_IMAGE="${LZ_IMAGE:-lazarus-env:0.1}"
: "${LZ_BUILD:?Set LZ_BUILD to an absolute path for the toolchain/build area (see BUILD.md)}"
LZ_PROJECT="$(cd "$(dirname "$0")/.." && pwd)"
LZ_CPUS="${LZ_CPUS:-6}"

avail_root_mib=$(df -B1M --output=avail / | tail -1)
if [ "$avail_root_mib" -lt 5120 ]; then
  echo "Refusing to run: / has only ${avail_root_mib} MiB free (floor 4 GiB + 1 GiB margin)" >&2; exit 3
fi
mkdir -p "$LZ_BUILD"/{ps3dev,tmp,home,logs}

exec docker run --rm \
  --user "$(id -u):$(id -g)" \
  --cap-drop ALL --security-opt no-new-privileges \
  --cpus "$LZ_CPUS" \
  -e HOME=/work/home -e TMPDIR=/work/tmp \
  -v "$LZ_BUILD":/work \
  -v "$LZ_BUILD/ps3dev":/opt/ps3dev \
  -v "$LZ_PROJECT":/project \
  -w /project \
  "$LZ_IMAGE" "$@"
