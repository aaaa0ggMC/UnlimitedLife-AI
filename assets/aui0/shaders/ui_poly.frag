#version 450
layout(push_constant) uniform Push {
    vec2 inv_viewport, mask_origin, mask_size, mask_cs;
} pc;
layout(location = 0) in vec2 v_screen;
layout(location = 1) in vec4 v_color;
layout(location = 0) out vec4 out_color;

void main() {
    if (pc.mask_size.x > 0.0) {
        vec2 rel = v_screen - pc.mask_origin;
        vec2 q = vec2(dot(pc.mask_cs, rel), pc.mask_cs.x * rel.y - pc.mask_cs.y * rel.x);
        if (q.x < 0.0 || q.y < 0.0 || q.x >= pc.mask_size.x || q.y >= pc.mask_size.y) discard;
    }
    out_color = v_color;
}
