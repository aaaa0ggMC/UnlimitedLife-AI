#version 450

// Per-Instance 64B 字形（与 ave0::DefaultGlyphInstance 100% 兼容，保持 binding 0 满 cache line）
layout(location = 0) in vec2  in_pos;
layout(location = 1) in vec2  in_size;
layout(location = 2) in vec4  in_uv_or_em;
layout(location = 3) in vec4  in_color;
layout(location = 4) in float in_rotation_rad;
layout(location = 5) in float in_italic_shear;
layout(location = 6) in uint  in_resource_id;
layout(location = 7) in float in_bold_weight;

layout(push_constant) uniform PushConstants {
    vec2  inv_viewport;
    vec2  offset;
    float zoom;
    float param0;
    float param1;
    float param2;
    vec2  mask_origin; // 旋转祖先裁剪框（图层空间原点）
    vec2  mask_size;   // <= 0 表示无旋转裁剪
    vec2  mask_cs;     // (cos, sin)
} pc;

layout(location = 0) out vec2       v_coord;
layout(location = 1) out vec4       v_color;
layout(location = 2) flat out uint  v_resource_id;
layout(location = 3) flat out float v_bold_weight;
layout(location = 4) out vec2       v_screen;

const vec2 kCorners[6] = vec2[6](
    vec2(0.0, 0.0),
    vec2(1.0, 0.0),
    vec2(1.0, 1.0),
    vec2(0.0, 0.0),
    vec2(1.0, 1.0),
    vec2(0.0, 1.0)
);

void main() {
    vec2 corner = kCorners[gl_VertexIndex % 6];
    vec2 local = (corner - vec2(0.5)) * in_size;
    local.x += (0.5 - corner.y) * in_italic_shear * in_size.y;

    float c = cos(in_rotation_rad);
    float s = sin(in_rotation_rad);
    vec2 rotated = vec2(local.x * c - local.y * s, local.x * s + local.y * c);

    vec2 center = in_pos + in_size * 0.5;
    vec2 screen_pos = (center + rotated) * pc.zoom + pc.offset;

    gl_Position = vec4(screen_pos * pc.inv_viewport * 2.0 - 1.0, 0.0, 1.0);
    v_coord = mix(in_uv_or_em.xy, in_uv_or_em.zw, corner);
    v_color = in_color;
    v_resource_id = in_resource_id;
    v_bold_weight = in_bold_weight;
    v_screen = screen_pos;
}
