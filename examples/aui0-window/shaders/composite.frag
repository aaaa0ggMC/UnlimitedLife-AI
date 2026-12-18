#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform sampler2D ui_tex;

void main() {
    // 深石板蓝线性背景渐变（输出到 sRGB 目标后呈深灰蓝），衬托文字与调试边框
    vec3 top_col = vec3(0.015, 0.022, 0.038);
    vec3 bot_col = vec3(0.006, 0.009, 0.016);
    vec3 bg = mix(top_col, bot_col, clamp(uv.y, 0.0, 1.0));
    vec4 ui = texture(ui_tex, uv);
    out_color = vec4(mix(bg, ui.rgb, ui.a), 1.0);
}
