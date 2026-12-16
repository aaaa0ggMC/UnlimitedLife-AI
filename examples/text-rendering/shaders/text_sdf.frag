#version 450

layout(set = 0, binding = 0) uniform sampler2DArray u_atlas;

layout(push_constant) uniform PushConstants {
    vec2 inv_viewport;
    float edge_threshold;   // 0.5 = 正常字重；< 0.5 = GPU 粗体；> 0.5 = 变细
    float outline_width;    // > 0 时开启 GPU 实时描边（SDF 距离单位）
    vec4 outline_color;
    float softness;
    float _pad0;
    float _pad1;
    float _pad2;
} pc;

layout(location = 0) in vec2 in_uv;
layout(location = 1) in float in_layer;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_frag;

void main() {
    float dist = texture(u_atlas, vec3(in_uv, in_layer)).r;
    // 屏幕空间自适应抗锯齿宽度：任意缩放/旋转下保持 1 像素级锐利边缘
    float aa = max(fwidth(dist) * 0.75, 0.002) + pc.softness;

    float fill_edge = pc.edge_threshold;
    float fill_alpha = smoothstep(fill_edge - aa, fill_edge + aa, dist);

    if (pc.outline_width > 0.001) {
        float outer_edge = max(0.02, fill_edge - pc.outline_width);
        float outer_alpha = smoothstep(outer_edge - aa, outer_edge + aa, dist);
        if (outer_alpha <= 0.001) {
            discard;
        }
        vec3 rgb = mix(pc.outline_color.rgb, in_color.rgb, fill_alpha);
        float a = outer_alpha * mix(pc.outline_color.a, in_color.a, fill_alpha);
        out_frag = vec4(rgb, a);
    } else {
        float a = fill_alpha * in_color.a;
        if (a <= 0.001) {
            discard;
        }
        out_frag = vec4(in_color.rgb, a);
    }
}
