#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(push_constant) uniform UiLayout {
    vec2 size;
    vec2 buttonOffset;
    vec2 buttonHalfSize;
    int selected;
    int hovered;
} ui;

float box(vec2 p, vec2 halfSize, float radius) {
    vec2 q = abs(p) - halfSize + radius;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

float icon(vec2 p, int id) {
    if (id == 0) {
        // 等轴立方体：六边形外轮廓和三条内棱。
        p.x = abs(p.x);
        float rim = max(p.x, dot(vec2(p.x, abs(p.y)), vec2(0.5, 0.866))) - 8.5;
        float edge = min(abs(p.y + 0.577 * p.x) * 0.866, length(vec2(p.x, min(p.y, 0.0))));
        return min(abs(rim), max(rim, edge));
    }
    float wave = 6.0 * sin(0.29 * p.x);
    return max(abs(p.x) - 10.0, abs(p.y - wave) / length(vec2(1.0, 1.74 * cos(0.29 * p.x))));
}

void main() {
    vec2 pixel = floor(uv * ui.size) + 0.5;
    vec2 extent = vec2(textureSize(scene, 0));
    vec2 local = pixel - floor((ui.size - extent) * 0.5);
    if (all(greaterThanEqual(local, vec2(0))) && all(lessThan(local, extent))) {
        outColor = textureLod(scene, local / extent, 0.0);
        return;
    }

    vec2 p = pixel - ui.size * 0.5;
    vec3 accent = ui.selected == 0 ? vec3(0.13, 0.66, 1.0) : vec3(0.94, 0.29, 0.65);
    float border = box(local - extent * 0.5, extent * 0.5 + 6.0, 6.0);
    vec3 color = vec3(0.005, 0.008, 0.016) + 0.016 * accent * exp(-max(border, 0.0) / 50.0);
    color = mix(color, vec3(0.035, 0.048, 0.075), 1.0 - smoothstep(-1.0, 0.0, border));
    color += 0.18 * accent * (1.0 - smoothstep(0.0, 1.0, abs(border)));

    int id = p.x < 0.0 ? 0 : 1;
    vec2 b = vec2(abs(p.x), p.y) - ui.buttonOffset;
    float scale = ui.buttonHalfSize.y / 20.0;
    float d = box(b, ui.buttonHalfSize, 9.0 * scale);
    vec3 fill = id == ui.selected ? accent : vec3(0.035, 0.048, 0.075);
    if (id == ui.hovered) fill += 0.08;
    vec3 ink = id == ui.selected ? vec3(0.008, 0.02, 0.04) : vec3(0.6, 0.73, 0.95);
    fill = mix(fill, ink, 1.0 - smoothstep(0.5, 1.5, icon(b / scale, id)));
    outColor = vec4(mix(color, fill, 1.0 - smoothstep(-0.5, 0.5, d)), 1.0);
}
