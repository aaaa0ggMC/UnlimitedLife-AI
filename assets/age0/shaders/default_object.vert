#version 450

// ============================================================================
// AGE0 默认 3D 物体顶点着色器（同时作为自定义物体着色器的标准 ABI 参考）
//
// 自定义着色器若希望被 AGE0 3D 渲染管线正常调用，需满足以下输入/常量规范：
// 1. 顶点输入（严格对齐 age0::MeshVertex，48 bytes）：
//      layout(location = 0) in vec3 in_pos;     // 局部空间位置
//      layout(location = 1) in vec3 in_normal;  // 局部空间法线
//      layout(location = 2) in vec2 in_uv;      // 主纹理坐标
//      layout(location = 3) in vec4 in_tangent; // 切线 (xyz) + 副切线手性 (w)
// 2. 基座 PushConstant（严格对齐 age0::RenderConstants，128 bytes）：
//      mat4 model_matrix; // 实体世界矩阵（Transform::world()）
//      mat4 vp_matrix;    // 当前 RenderTarget 绑定 Camera 的 View-Projection 矩阵
//    约定在 VS 中完成 vp_matrix * model_matrix * vec4(in_pos, 1.0) 变换。
// ============================================================================

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_tangent;

layout(push_constant) uniform RenderConstants {
    mat4 model_matrix;
    mat4 vp_matrix;
} pc;

layout(location = 0) out vec3 v_world_pos;
layout(location = 1) out vec3 v_world_normal;
layout(location = 2) out vec2 v_uv;
layout(location = 3) out vec4 v_world_tangent;

void main() {
    vec4 world_pos = pc.model_matrix * vec4(in_pos, 1.0);
    gl_Position     = pc.vp_matrix * world_pos;
    v_world_pos     = world_pos.xyz;
    v_world_normal  = normalize(mat3(pc.model_matrix) * in_normal);
    v_uv            = in_uv;
    v_world_tangent = vec4(normalize(mat3(pc.model_matrix) * in_tangent.xyz), in_tangent.w);
}
