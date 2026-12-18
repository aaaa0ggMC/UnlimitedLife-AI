#version 450

layout(set = 0, binding = 0) uniform sampler2DArray u_atlas;

layout(push_constant) uniform PushConstants {
    vec2  inv_viewport;
    vec2  offset;
    float zoom;
    float alpha_gamma;
    float param1;
    float param2;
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
    float cov = texture(u_atlas, vec3(v_coord, float(v_resource_id))).r;
    if (cov <= 0.001) discard;
    cov = pow(clamp(cov, 0.0, 1.0), max(pc.alpha_gamma, 0.05));
    out_color = vec4(v_color.rgb, v_color.a * cov);
}
