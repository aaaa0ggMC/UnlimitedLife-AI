#version 460

layout(location = 0) in vec3 v_view_pos;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0) uniform CameraFogUbo {
    mat4 view;
    mat4 proj;
    vec4 fog_color;   // rgb = 雾色，a 未用
    vec4 fog_params;  // x = start，y = end，zw 未用
} ubo;

layout(set = 0, binding = 1) uniform sampler2D tex;

void main() {
    vec3 scene = texture(tex, v_uv).rgb;

    // 全局线性雾：片元到摄像机的距离 dist，
    // dist >= end 时完全等于雾色，dist <= start 时完全不受影响。
    float dist = length(v_view_pos);
    float range = max(ubo.fog_params.y - ubo.fog_params.x, 1e-4);
    float factor = clamp((ubo.fog_params.y - dist) / range, 0.0, 1.0);

    out_color = vec4(mix(ubo.fog_color.rgb, scene, factor), 1.0);
}
