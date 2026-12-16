#version 450

layout(set = 0, binding = 0) uniform sampler2DArray u_atlas;

layout(push_constant) uniform PushConstants {
    vec2  inv_viewport;
    vec2  offset;
    float zoom;
    float alpha_gamma;
    float param1;
    float param2;
} pc;

layout(location = 0) in vec2       v_coord;
layout(location = 1) in vec4       v_color;
layout(location = 2) flat in uint  v_resource_id;
layout(location = 3) flat in float v_bold_weight;

layout(location = 0) out vec4 out_color;

void main() {
    float cov = texture(u_atlas, vec3(v_coord, float(v_resource_id))).r;
    if (cov <= 0.001) discard;
    cov = pow(clamp(cov, 0.0, 1.0), max(pc.alpha_gamma, 0.05));
    out_color = vec4(v_color.rgb, v_color.a * cov);
}
