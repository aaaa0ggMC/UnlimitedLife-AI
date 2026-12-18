#version 450
layout(push_constant) uniform Push {
    vec2 inv_viewport, mask_origin, mask_size, mask_cs;
} pc;
layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec4 in_color;
layout(location = 0) out vec2 v_screen;
layout(location = 1) out vec4 v_color;

void main() {
    gl_Position = vec4(in_pos * pc.inv_viewport * 2.0 - 1.0, 0.0, 1.0);
    v_screen = in_pos;
    v_color = in_color;
}
