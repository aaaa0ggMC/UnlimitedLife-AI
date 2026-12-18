#version 450

layout(push_constant) uniform PushConstants {
    vec2  inv_viewport;
    vec2  mask_origin;
    vec2  mask_size;
    vec2  mask_cs;
} pc;

layout(location = 0) in vec2  v_local;
layout(location = 1) in vec2  v_screen;
layout(location = 2) flat in vec2  v_half;
layout(location = 3) flat in vec4  v_fill;
layout(location = 4) flat in vec4  v_border;
layout(location = 5) flat in float v_radius;
layout(location = 6) flat in float v_border_width;

layout(location = 0) out vec4 out_color;

float sd_round_box(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

void main() {
    if (pc.mask_size.x > 0.0) {
        vec2 rel = v_screen - pc.mask_origin;
        vec2 mq = vec2(pc.mask_cs.x * rel.x + pc.mask_cs.y * rel.y,
                       pc.mask_cs.x * rel.y - pc.mask_cs.y * rel.x);
        if (mq.x < 0.0 || mq.y < 0.0 || mq.x >= pc.mask_size.x || mq.y >= pc.mask_size.y) discard;
    }

    float d = sd_round_box(v_local, v_half, v_radius);
    float aa = max(fwidth(d), 0.5);
    float outer = smoothstep(aa, -aa, d);
    if (outer <= 0.001) discard;

    vec4 col = vec4(v_fill.rgb, v_fill.a * outer);
    if (v_border_width > 0.0 && v_border.a > 0.0) {
        float inner = smoothstep(aa, -aa, d + v_border_width);
        float ba = v_border.a * clamp(outer - inner, 0.0, 1.0);
        float oa = ba + col.a * (1.0 - ba);
        if (oa > 0.001) {
            col.rgb = (v_border.rgb * ba + col.rgb * col.a * (1.0 - ba)) / oa;
            col.a = oa;
        }
    }
    if (col.a <= 0.001) discard;
    out_color = col;
}
