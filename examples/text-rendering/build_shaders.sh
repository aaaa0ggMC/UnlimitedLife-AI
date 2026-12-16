#!/usr/bin/env bash
set -euo pipefail
source_dir="$(cd -- "$(dirname -- "$0")" && pwd)/shaders"
output_dir="${1:-$(dirname -- "$source_dir")/../../assets/text-rendering/shaders}"
mkdir -p "$output_dir"

glslangValidator -V "$source_dir/text_atlas.vert" -o "$output_dir/text-atlas-vert.spv"
glslangValidator -V "$source_dir/text_atlas.frag" -o "$output_dir/text-atlas-frag.spv"
glslangValidator -V "$source_dir/text_sdf.vert" -o "$output_dir/text-sdf-vert.spv"
glslangValidator -V "$source_dir/text_sdf.frag" -o "$output_dir/text-sdf-frag.spv"
glslangValidator -V "$source_dir/text_curve.vert" -o "$output_dir/text-curve-vert.spv"
glslangValidator -V "$source_dir/text_curve.frag" -o "$output_dir/text-curve-frag.spv"
glslangValidator -V "$source_dir/text_instanced.vert" -o "$output_dir/text-instanced-vert.spv"
glslangValidator -V "$source_dir/text_instanced_atlas.frag" -o "$output_dir/text-instanced-atlas-frag.spv"
glslangValidator -V "$source_dir/text_instanced_sdf.frag" -o "$output_dir/text-instanced-sdf-frag.spv"
glslangValidator -V "$source_dir/text_instanced_curve.frag" -o "$output_dir/text-instanced-curve-frag.spv"
