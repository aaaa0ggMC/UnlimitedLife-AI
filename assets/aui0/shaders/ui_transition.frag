#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 out_color;
layout(set = 0, binding = 0) uniform sampler2D u_old_tex;
layout(set = 0, binding = 1) uniform sampler2D u_new_tex;
layout(push_constant) uniform TransitionPC {
    float progress;
    float aspect;
    vec2 origin;
    float softness;
    uint kind;
    vec2 pad;
} pc;

vec4 composite(sampler2D layer, vec2 pos) {
    vec3 bg = mix(vec3(0.015, 0.022, 0.038), vec3(0.006, 0.009, 0.016), clamp(pos.y, 0.0, 1.0));
    vec4 tex = textureLod(layer, pos, 0.0);
    return vec4(mix(bg, tex.rgb, tex.a), 1.0);
}

void main() {
    float p = pc.progress;
    if (pc.kind == 2u) {
        out_color = uv.x < 1.0 - p ? composite(u_old_tex, uv + vec2(p, 0))
                                   : composite(u_new_tex, uv - vec2(1.0 - p, 0));
    } else if (pc.kind == 3u) {
        out_color = uv.x < p ? composite(u_new_tex, uv + vec2(1.0 - p, 0))
                             : composite(u_old_tex, uv - vec2(p, 0));
    } else {
        float mask = p;
        if (pc.kind == 1u && p > 0.0 && p < 1.0) {
            vec2 scale = vec2(pc.aspect, 1.0);
            // The farthest corner maximizes both component distances.
            float max_r = length(max(pc.origin, 1.0 - pc.origin) * scale);
            float s = max(pc.softness, 0.00001);
            float r = p * (max_r + s);
            float d = length((uv - pc.origin) * scale);
            mask = 1.0 - smoothstep(r - s, r + s, d);
        }
        out_color = mix(composite(u_old_tex, uv), composite(u_new_tex, uv), mask);
    }
}
