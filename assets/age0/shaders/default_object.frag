#version 450

// ============================================================================
// AGE0 默认 3D 物体片元着色器（无光照法线着色，免配置光源即可观察几何轮廓）
//
// 输出规范：
//   layout(location = 0) out vec4 out_color; // 写入 RenderTarget 主颜色附件 0
// ============================================================================

layout(location = 0) in vec3 v_world_normal;
layout(location = 1) in vec2 v_uv;
layout(location = 2) in vec4 v_world_tangent;

layout(location = 0) out vec4 out_color;

void main() {
    // 默认无光照简易着色：用世界法线给出清晰的立体轮廓与微弱玉石/象牙色调
    vec3 n = normalize(v_world_normal);
    float hemi = clamp(n.y * 0.5 + 0.5, 0.0, 1.0);
    float key  = clamp(dot(n, normalize(vec3(0.45, 0.75, 0.50))) * 0.5 + 0.5, 0.0, 1.0);
    vec3 cool_shadow = vec3(0.18, 0.28, 0.34);
    vec3 warm_jade   = vec3(0.76, 0.88, 0.82);
    vec3 base = mix(cool_shadow, warm_jade, 0.35 * hemi + 0.65 * key);
    base += 1e-6 * (v_uv.x + v_world_tangent.w);
    out_color = vec4(base, 1.0);
}
