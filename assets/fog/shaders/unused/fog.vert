#version 460

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;

layout(location = 0) out vec3 v_view_pos;
layout(location = 1) out vec2 v_uv;

layout(set = 0, binding = 0) uniform CameraFogUbo {
    mat4 view;
    mat4 proj;
    vec4 fog_color;   // rgb = 雾色，a 未用
    vec4 fog_params;  // x = start，y = end，zw 未用
} ubo;

layout(push_constant) uniform PushConstant {
    mat4 model;
} push;

void main() {
    vec4 view_pos = ubo.view * push.model * vec4(in_pos, 1.0);
    v_view_pos = view_pos.xyz;
    v_uv = in_uv;
    gl_Position = ubo.proj * view_pos;
}
