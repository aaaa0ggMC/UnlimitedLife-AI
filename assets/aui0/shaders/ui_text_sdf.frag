#version 450

layout(set = 0, binding = 0) uniform sampler2DArray u_sdf_atlas;

layout(push_constant) uniform PushConstants {
    vec2  inv_viewport;
    vec2  offset;
    float zoom;
    float softness;
    float outline_width;
    float outline_alpha;
    vec2  mask_origin;
    vec2  mask_size;
    vec2  mask_cs;
} pc;

layout(location = 0) in vec2       v_coord;
layout(location = 1) in vec4       v_color;
layout(location = 2) flat in uint  v_resource_id;
layout(location = 3) flat in float v_bold_weight;
layout(location = 4) in vec2       v_screen;

layout(location = 0) out vec4 out_color;

void main() {
    if (pc.mask_size.x > 0.0) {
        vec2 rel = v_screen - pc.mask_origin;
        vec2 mq = vec2(pc.mask_cs.x * rel.x + pc.mask_cs.y * rel.y,
                       pc.mask_cs.x * rel.y - pc.mask_cs.y * rel.x);
        if (mq.x < 0.0 || mq.y < 0.0 || mq.x >= pc.mask_size.x || mq.y >= pc.mask_size.y) discard;
    }
    float dist = texture(u_sdf_atlas, vec3(v_coord, float(v_resource_id))).r;
    float edge = clamp(0.5 - v_bold_weight, 0.05, 0.95);
    float w = clamp(fwidth(dist) * max(pc.softness, 0.25), 0.002, 0.14);
    float fill_alpha = smoothstep(edge - w, edge + w, dist);

    if (pc.outline_width > 0.001) {
        float outer_edge = max(edge - pc.outline_width, 0.02);
        float outer_alpha = smoothstep(outer_edge - w, outer_edge + w, dist);
        if (outer_alpha <= 0.001) discard;
        vec3 outline_rgb = vec3(0.05, 0.06, 0.09);
        vec3 rgb = mix(outline_rgb, v_color.rgb, fill_alpha);
        float a = mix(outer_alpha * max(pc.outline_alpha, 0.85), 1.0, fill_alpha) * outer_alpha;
        out_color = vec4(rgb, v_color.a * a);
    } else {
        if (fill_alpha <= 0.001) discard;
        out_color = vec4(v_color.rgb, v_color.a * fill_alpha);
    }
}
