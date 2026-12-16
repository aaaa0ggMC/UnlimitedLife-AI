#version 450

layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec2 in_em;
layout(location = 2) in uint in_glyph_idx;
layout(location = 3) in vec4 in_color;

layout(push_constant) uniform PushConstants {
    vec2 inv_viewport;
    uint dual_axis;
    float alpha_gamma;
} pc;

layout(location = 0) out vec2 out_em;
layout(location = 1) flat out uint out_glyph_idx;
layout(location = 2) out vec4 out_color;

void main() {
    vec2 ndc = in_pos * pc.inv_viewport * 2.0 - vec2(1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    out_em = in_em;
    out_glyph_idx = in_glyph_idx;
    out_color = in_color;
}
