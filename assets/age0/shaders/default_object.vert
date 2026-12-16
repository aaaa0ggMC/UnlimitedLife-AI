#version 450
// ============================================================================
// AGE0 Builtin Default 3D Object Vertex Shader
// ============================================================================
// [自定义着色器接入规范]
// 若希望你的自定义着色器能被 age0::RenderTarget::draw_mesh / age0::Scene::draw
// 正常驱动，请遵循以下 ABI 约束：
// 1. 顶点输入（对齐 age0::MeshVertex，48 bytes）：
//      location = 0: vec3 in_position
//      location = 1: vec3 in_normal
//      location = 2: vec2 in_uv
//      location = 3: vec4 in_tangent
// 2. Push Constants（对齐 age0::RenderConstants，128 bytes，Vertex 阶段）：
//      mat4 model_matrix; // 物体世界变换矩阵（用于世界空间坐标与法线光照计算）
//      mat4 mvp_matrix;   // CPU 预计算并完成 AABB 视锥剔除后的 vp * model 矩阵
// 3. 传给片元着色器的输出：
//      location = 0: vec3 v_world_pos
//      location = 1: vec3 v_world_normal
//      location = 2: vec2 v_uv
//      location = 3: vec4 v_world_tangent
// ============================================================================

layout(push_constant) uniform RenderConstants {
    mat4 model_matrix;
    mat4 mvp_matrix;
} pc;

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_tangent;

layout(location = 0) out vec3 v_world_pos;
layout(location = 1) out vec3 v_world_normal;
layout(location = 2) out vec2 v_uv;
layout(location = 3) out vec4 v_world_tangent;

void main() {
    vec4 pos4       = vec4(in_position, 1.0);
    vec4 world_pos  = pc.model_matrix * pos4;
    gl_Position     = pc.mvp_matrix * pos4;
    v_world_pos     = world_pos.xyz;
    v_world_normal  = normalize(mat3(pc.model_matrix) * in_normal);
    v_uv            = in_uv;
    v_world_tangent = vec4(normalize(mat3(pc.model_matrix) * in_tangent.xyz), in_tangent.w);
}
