#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D ui_tex;

void main() {
    vec4 ui = texture(ui_tex, uv);
    out_color = ui.a > 1e-5 ? vec4(ui.rgb / ui.a, ui.a) : vec4(0.0);
}
