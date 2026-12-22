#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="${ROOT}/probe/vulkan/NX2Capture-Vulkan.nro"
DST_DIR="${ROOT}/dist"
DST="${DST_DIR}/NX2Capture-Vulkan.nro"
DEPLOY="${DST_DIR}/deploy"
APP_DIR="${DEPLOY}/switch"

if [[ ! -f "$SRC" && ! -f "$DST" ]]; then
  echo "package.sh: missing NRO — run scripts/build.sh first." >&2
  exit 1
fi

mkdir -p "$DST_DIR" "$APP_DIR"
if [[ -f "$SRC" ]]; then
  cp -f "$SRC" "$DST"
fi
sha256sum "$DST" | awk '{print $1 "  NX2Capture-Vulkan.nro"}' > "${DST}.sha256"
cp -f "$DST" "${APP_DIR}/NX2Capture-Vulkan.nro"

cat > "${APP_DIR}/INSTALL.txt" <<'EOF'
NX2Capture-Vulkan Switch 2 / kaiHEN — first hardware test
========================================================

Copy:

  dist/deploy/switch/NX2Capture-Vulkan.nro
    -> sdmc:/switch/NX2Capture-Vulkan.nro

Launch: boot kaiHEN, hold R on a native Switch 2 title to open hbmenu,
then start NX2Capture-Vulkan.

Controls:
  Y          toggle overlay
  X          cycle Minimal / Compact / Full
  D-pad      nudge overlay
  L / R      decrease / increase opacity by 25 percent
             Overlay shows OPA nn%. Each press is logged.
  A          screenshot PNG (manual only)
  B          screenshot PNG plus raw RGBA (manual only)
  ZR         logs that video is USB-only; no SD clip
  +          exit (release Plus first if it was held at launch)

Logs:
  sdmc:/switch/nx2-capture/NX2Capture-Vulkan.log
  sdmc:/switch/nx2-capture/NX2Capture-Vulkan-stats.log
Screenshots:
  sdmc:/switch/nx2-capture/screenshots/
Clips:
  written by nx2cap on the computer over USB

Host-built NRO is not Switch 2 hardware verification.
EOF

cat > "${DEPLOY}/MANIFEST.txt" <<EOF
NX2Capture-Vulkan deploy package
Generated: $(date -Iseconds)
NRO: ${APP_DIR}/NX2Capture-Vulkan.nro
SHA-256: $(sha256sum "$DST" | awk '{print $1}')
Size: $(stat -c%s "$DST") bytes
Log: sdmc:/switch/nx2-capture/NX2Capture-Vulkan.log
Hardware: not verified
EOF

echo "Packaged $DST"
ls -la "$DST"
sha256sum "$DST"
