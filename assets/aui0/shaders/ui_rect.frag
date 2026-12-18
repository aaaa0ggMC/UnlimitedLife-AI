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
layout(location = 3) flat in vec4 v_fill0;
layout(location = 4) flat in vec4 v_fill1;
layout(location = 5) flat in vec4 v_border;
layout(location = 6) flat in vec4 v_bw;
layout(location = 7) flat in vec4 v_params;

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

    float v_radius = v_params.y, softness = v_params.z;
    float d = sd_round_box(v_local, v_half, v_radius);
    if (softness > 0.001) {
        float alpha = 1.0 - smoothstep(-softness, softness * 1.6, d);
        if (alpha <= 0.001) discard;
        out_color = vec4(v_fill0.rgb, v_fill0.a * alpha);
        return;
    }
    float aa = max(fwidth(d), 0.5);
    float outer = 1.0 - smoothstep(-aa, aa, d);
    if (outer <= 0.001) discard;

    vec4 fill = v_fill0;
    if (v_fill1.a > 0.0001) {
        vec2 dir = vec2(sin(v_params.w), -cos(v_params.w));
        float proj = dot(v_local, dir) / max(dot(v_half, abs(dir)), 0.0001);
        float t = clamp(proj * 0.5 + 0.5, 0.0, 1.0);
        vec4 pm = mix(vec4(v_fill0.rgb * v_fill0.a, v_fill0.a), vec4(v_fill1.rgb * v_fill1.a, v_fill1.a), t);
        fill = pm.a > 0.0001 ? vec4(pm.rgb / pm.a, pm.a) : vec4(0.0);
    }
    vec4 col = vec4(fill.rgb, fill.a * outer);
    vec4 bw = v_bw;
    float max_bw = max(max(bw.x, bw.y), max(bw.z, bw.w));
    if (max_bw > 0.0 && v_border.a > 0.0) {
        vec2 inner_half = max(v_half - vec2(bw.y + bw.w, bw.x + bw.z) * 0.5, vec2(0.0));
        vec2 inner_center = vec2(bw.w - bw.y, bw.x - bw.z) * 0.5;
        float di = sd_round_box(v_local - inner_center, inner_half, max(v_radius - max_bw, 0.0));
        float inner = 1.0 - smoothstep(-aa, aa, di);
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
