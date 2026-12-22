#!/usr/bin/env bash
# Build NX2Capture-Vulkan.nro with the shared ounce-devkit Docker image.
# Does not rebuild sibling projects. Host build is not hardware verification.
set -euo pipefail

PROJ="$(cd "$(dirname "$0")/.." && pwd)"
IMAGE="${OUNCE_DEVKIT_IMAGE:-ounce-devkit}"
HOST_UID="$(id -u)"
HOST_GID="$(id -g)"

if ! command -v docker >/dev/null 2>&1; then
  echo "scripts/build.sh: docker is required (official ounce-devkit path)." >&2
  exit 1
fi

if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
  echo "scripts/build.sh: docker image '$IMAGE' is missing." >&2
  exit 1
fi

echo "Building NX2Capture-Vulkan with $IMAGE ..."
docker run --rm --network=host \
  -v "$PROJ:/build/nx2-capture-sdk" \
  -w /build/nx2-capture-sdk/probe/vulkan \
  -e "HOST_UID=$HOST_UID" \
  -e "HOST_GID=$HOST_GID" \
  "$IMAGE" \
  bash -lc '
    set -euo pipefail
    trap '\''chown -R "$HOST_UID:$HOST_GID" /build/nx2-capture-sdk 2>/dev/null || true'\'' EXIT
    make clean
    make dist
  '

bash "$PROJ/scripts/package.sh"
bash "$PROJ/scripts/check-nro.sh" "$PROJ/dist/NX2Capture-Vulkan.nro" \
  "$PROJ/probe/vulkan/NX2Capture-Vulkan.elf"

echo
echo "Artifact: $PROJ/dist/NX2Capture-Vulkan.nro"
ls -la "$PROJ/dist/NX2Capture-Vulkan.nro"
sha256sum "$PROJ/dist/NX2Capture-Vulkan.nro"
