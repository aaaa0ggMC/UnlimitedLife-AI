#version 450

layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in float in_layer;
layout(location = 3) in vec4 in_color;

layout(push_constant) uniform PushConstants {
    vec2 inv_viewport;
    float edge_threshold;   // 0.5 = 正常字重；< 0.5 = GPU 粗体；> 0.5 = 变细
    float outline_width;    // > 0 时开启 GPU 实时描边（SDF 距离单位）
    vec4 outline_color;
    float softness;         // 额外柔边系数（0 = 仅用 fwidth 屏幕像素抗锯齿）
    float _pad0;
    float _pad1;
    float _pad2;
} pc;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out float out_layer;
layout(location = 2) out vec4 out_color;

void main() {
    vec2 ndc = in_pos * pc.inv_viewport * 2.0 - vec2(1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    out_uv = in_uv;
    out_layer = in_layer;
    out_color = in_color;
}
