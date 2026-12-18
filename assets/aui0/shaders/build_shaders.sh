#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"

compile() {
    glslc -O "$1" -o "$2"
}

if [[ ${1:-} == --transition-only ]]; then
    compile ui_transition.frag ui-transition-frag.spv
    exit 0
fi
compile ui_poly.vert       ui-poly-vert.spv
compile ui_poly.frag       ui-poly-frag.spv
if [[ ${1:-} == --poly-only ]]; then exit 0; fi
compile ui_fullscreen.vert ui-fullscreen-vert.spv
compile ui_composite.frag  ui-composite-frag.spv
compile ui_rect.vert       ui-rect-vert.spv
compile ui_rect.frag       ui-rect-frag.spv
compile ui_text.vert       ui-text-vert.spv
compile ui_text_atlas.frag ui-text-atlas-frag.spv
compile ui_text_sdf.frag   ui-text-sdf-frag.spv
compile ui_text_curve.frag ui-text-curve-frag.spv
compile ui_transition.frag ui-transition-frag.spv
echo "Compiled 11 aui0 shaders to SPIR-V."
