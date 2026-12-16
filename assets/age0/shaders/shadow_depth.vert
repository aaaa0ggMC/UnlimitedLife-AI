#version 450
// ============================================================================
// AGE0 Builtin Depth-Only Shadow Atlas Vertex Shader
// ============================================================================
// 用于 Cached + Time-Sliced Shadow Atlas 分块深度渲染（无 Fragment Shader，零颜色带宽）
// - 顶点输入：仅使用 location = 0 (vec3 in_position)，复用 MeshVertex 48B 步长
// - Push Constant（64 bytes，Vertex 阶段）：mat4 light_mvp
// ============================================================================

layout(push_constant) uniform ShadowPushConstants {
    mat4 light_mvp;
} pc;

layout(location = 0) in vec3 in_position;

void main() {
    gl_Position = pc.light_mvp * vec4(in_position, 1.0);
}
