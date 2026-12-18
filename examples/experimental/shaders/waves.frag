#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(push_constant) uniform Clock { float seconds; } clockData;

void main() {
    vec2 p = uv - 0.5;
    float t = clockData.seconds;
    vec3 color = vec3(0.015, 0.009, 0.042);
    for (int i = 0; i < 12; ++i) {
        float k = float(i) / 11.0;
        float y = 0.18 * sin(9.0 * p.x + t + k * 3.0) + 0.09 * cos(15.0 * p.x - t + k);
        float d = abs(p.y - y) / max(fwidth(p.y - y), 0.0001);
        vec3 tint = mix(vec3(0.23, 0.29, 1.0), vec3(1.0, 0.19, 0.44), k);
        color += tint * (0.9 / (1.0 + d*d) + 0.05 * exp(-0.09 * d));
    }
    outColor = vec4(color, 1.0);
}
