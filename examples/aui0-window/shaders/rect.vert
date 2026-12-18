#version 450

// Per-Instance 圆角矩形（与 C++ RectInstance 64B 严格匹配）
layout(location = 0) in vec2  in_center;       // 图层像素空间中心
layout(location = 1) in vec2  in_size;         // 宽高（像素）
layout(location = 2) in vec4  in_fill;         // 线性 RGBA 填充色
layout(location = 3) in vec4  in_border;       // 线性 RGBA 边框色
layout(location = 4) in float in_rotation_rad; // 顺时针旋转弧度（Y 轴向下）
layout(location = 5) in float in_radius;       // 圆角半径
layout(location = 6) in float in_border_width; // 边框宽度
layout(location = 7) in float in_pad;

layout(push_constant) uniform PushConstants {
    vec2  inv_viewport;
    vec2  mask_origin;   // 可选旋转祖先裁剪框（世界局部原点）
    vec2  mask_size;     // mask_size.x <= 0 表示无旋转裁剪
    vec2  mask_cs;       // (cos, sin)
} pc;

layout(location = 0) out vec2  v_local;
layout(location = 1) out vec2  v_screen;
layout(location = 2) flat out vec2  v_half;
layout(location = 3) flat out vec4  v_fill;
layout(location = 4) flat out vec4  v_border;
layout(location = 5) flat out float v_radius;
layout(location = 6) flat out float v_border_width;

const vec2 kCorners[6] = vec2[6](
    vec2(-0.5, -0.5),
    vec2( 0.5, -0.5),
    vec2( 0.5,  0.5),
    vec2(-0.5, -0.5),
    vec2( 0.5,  0.5),
    vec2(-0.5,  0.5)
);

void main() {
    vec2 half_size = in_size * 0.5;
    vec2 padded = in_size + vec2(2.0); // 1px 抗锯齿外扩
    vec2 local = kCorners[gl_VertexIndex % 6] * padded;
    float c = cos(in_rotation_rad);
    float s = sin(in_rotation_rad);
    vec2 rot = vec2(local.x * c - local.y * s, local.x * s + local.y * c);
    vec2 screen = in_center + rot;
    vec2 ndc = screen * pc.inv_viewport * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);

    v_local = local;
    v_screen = screen;
    v_half = half_size;
    v_fill = in_fill;
    v_border = in_border;
    v_radius = clamp(in_radius, 0.0, min(half_size.x, half_size.y));
    v_border_width = max(in_border_width, 0.0);
}
