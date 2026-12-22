#!/usr/bin/env bash
# Compile overlay and probe GLSL to SPIR-V and embed C arrays.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${ROOT}/build"
mkdir -p "$BUILD" "$ROOT/probe/vulkan/source"

if ! command -v glslangValidator >/dev/null 2>&1; then
  echo "compile_shaders.sh: glslangValidator is required." >&2
  exit 1
fi

compile() {
  local src="$1" dst="$2" stage="$3"
  echo "SPIR-V  $src -> $dst"
  glslangValidator -V --target-env vulkan1.1 -S "$stage" "$src" -o "$dst"
}

compile "$ROOT/shaders/overlay.vert" "$BUILD/overlay.vert.spv" vert
compile "$ROOT/shaders/overlay.frag" "$BUILD/overlay.frag.spv" frag
compile "$ROOT/probe/vulkan/shaders/scene.vert" "$BUILD/scene.vert.spv" vert
compile "$ROOT/probe/vulkan/shaders/scene.frag" "$BUILD/scene.frag.spv" frag

python3 "$ROOT/scripts/embed_spv.py" \
  "$BUILD/overlay_vk_spv.h" \
  overlay_vert_spv "$BUILD/overlay.vert.spv" \
  overlay_frag_spv "$BUILD/overlay.frag.spv"

python3 "$ROOT/scripts/embed_spv.py" \
  "$ROOT/probe/vulkan/source/shaders_spv.h" \
  scene_vert_spv "$BUILD/scene.vert.spv" \
  scene_frag_spv "$BUILD/scene.frag.spv"
