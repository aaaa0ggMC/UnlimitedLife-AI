#version 450

layout(set = 0, binding = 0) uniform sampler2DArray u_atlas;

layout(push_constant) uniform PushConstants {
    vec2 inv_viewport;
    float alpha_gamma;
    float _pad;
} pc;

layout(location = 0) in vec2 in_uv;
layout(location = 1) in float in_layer;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_frag;

void main() {
    float cov = texture(u_atlas, vec3(in_uv, in_layer)).r;
    if (cov <= 0.001) {
        discard;
    }
    // 可调 coverage gamma（用于在 sRGB Swapchain 下直观对比黑底/白底的字重感知）
    float a = pow(clamp(cov, 0.0, 1.0), pc.alpha_gamma) * in_color.a;
    out_frag = vec4(in_color.rgb, a);
}
