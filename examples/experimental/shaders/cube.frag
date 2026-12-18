#version 450

layout(location = 0) in vec3 worldNormal;
layout(location = 1) in vec2 faceUV;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 light = normalize(vec3(-0.5, 0.9, 0.6));
    float diffuse = max(dot(normalize(worldNormal), light), 0.0);
    vec3 blue = vec3(0.055, 0.38, 0.85) * (0.25 + 0.85 * diffuse);

    // 用面内 UV 勾出十二条棱，不显示三角形对角线。
    vec2 edge = min(faceUV, 1.0 - faceUV) / max(fwidth(faceUV), vec2(1e-6));
    float fill = smoothstep(0.0, 1.2, min(edge.x, edge.y));
    outColor = vec4(mix(vec3(0.55, 0.88, 1.0), blue, fill), 1.0);
}
