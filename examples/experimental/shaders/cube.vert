#version 450

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 uv;

layout(push_constant) uniform Transform {
    mat4 model;
    mat4 viewProjection;
} transform;

layout(location = 0) out vec3 worldNormal;
layout(location = 1) out vec2 faceUV;

void main() {
    gl_Position = transform.viewProjection * transform.model * vec4(position, 1.0);
    worldNormal = mat3(transform.model) * normal;
    faceUV = uv;
}
