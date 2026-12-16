#version 450

// Slug-style GPU 二次贝塞尔曲线解析求值（水平 + 垂直 8-Band 空间加速 + Lengyel 根资格表）

struct CurveData {
    vec4 p01; // xy = p0, zw = p1
    vec4 p2;  // xy = p2
};

struct GlyphHeader {
    vec4 bbox;         // xy = min_em, zw = max_em
    uvec2 h_bands[8];  // x = offset in band_indices, y = count
    uvec2 v_bands[8];  // x = offset in band_indices, y = count
};

layout(std430, set = 0, binding = 0) readonly buffer CurveBuffer {
    CurveData curves[];
};

layout(std430, set = 0, binding = 1) readonly buffer BandIndexBuffer {
    uint band_indices[];
};

layout(std430, set = 0, binding = 2) readonly buffer GlyphHeaderBuffer {
    GlyphHeader headers[];
};

layout(push_constant) uniform PushConstants {
    vec2 inv_viewport;
    uint dual_axis;
    float alpha_gamma;
} pc;

layout(location = 0) in vec2 in_em;
layout(location = 1) flat in uint in_glyph_idx;
layout(location = 2) in vec4 in_color;

layout(location = 0) out vec4 out_frag;

// Eric Lengyel Slug 根资格判定码：根据 (p0.y > 0, p1.y > 0, p2.y > 0) 精确决定 t1 / t2 是否计入，
// 严格避免共享端点被重复计数或漏算导致水平/垂直裂纹。
uint calc_root_code(float y0, float y1, float y2) {
    uint i0 = floatBitsToUint(y0) >> 31u;
    uint i1 = floatBitsToUint(y1) >> 31u;
    uint i2 = floatBitsToUint(y2) >> 31u;
    uint shift = (i2 << 2u) | (i1 << 1u) | i0;
    return (0x2E74u >> (shift * 2u)) & 3u;
}

vec2 solve_horiz_poly(vec2 p0, vec2 p1, vec2 p2) {
    vec2 a = p0 - 2.0 * p1 + p2;
    vec2 b = p0 - p1;
    float ra = 1.0 / a.y;
    float rb = 0.5 / b.y;

    float d = sqrt(max(b.y * b.y - a.y * p0.y, 0.0));
    float t1 = (b.y - d) * ra;
    float t2 = (b.y + d) * ra;

    if (abs(a.y) < 1e-5) {
        t1 = p0.y * rb;
        t2 = t1;
    }
    return vec2(
        (a.x * t1 - 2.0 * b.x) * t1 + p0.x,
        (a.x * t2 - 2.0 * b.x) * t2 + p0.x
    );
}

void main() {
    GlyphHeader hdr = headers[in_glyph_idx];
    vec2 em_size = max(hdr.bbox.zw - hdr.bbox.xy, vec2(1e-5));
    vec2 norm = clamp((in_em - hdr.bbox.xy) / em_size, vec2(0.0), vec2(0.9999));

    vec2 em_per_pixel = max(fwidth(in_em), vec2(1e-5));
    vec2 pixels_per_em = 1.0 / em_per_pixel;

    // 1. 水平 +X 射线解析覆盖率（仅遍历当前 Y 所在 Band）
    uint hy = uint(norm.y * 8.0);
    uvec2 hb = hdr.h_bands[hy];
    float xcov = 0.0;
    float xwgt = 0.0;

    for (uint i = 0u; i < hb.y; ++i) {
        CurveData c = curves[band_indices[hb.x + i]];
        vec2 p0 = c.p01.xy - in_em;
        vec2 p1 = c.p01.zw - in_em;
        vec2 p2 = c.p2.xy  - in_em;

        uint code = calc_root_code(p0.y, p1.y, p2.y);
        if (code != 0u) {
            vec2 r = solve_horiz_poly(p0, p1, p2) * pixels_per_em.x;
            if ((code & 1u) != 0u) {
                xcov += clamp(r.x + 0.5, 0.0, 1.0);
                xwgt = max(xwgt, clamp(1.0 - abs(r.x) * 2.0, 0.0, 1.0));
            }
            if ((code & 2u) != 0u) {
                xcov -= clamp(r.y + 0.5, 0.0, 1.0);
                xwgt = max(xwgt, clamp(1.0 - abs(r.y) * 2.0, 0.0, 1.0));
            }
        }
    }

    float coverage = clamp(abs(xcov), 0.0, 1.0);

    // 2. 可选垂直 +Y 射线解析覆盖率（Slug 标准双向加权平均，消除近似水平笔画锯齿）
    if (pc.dual_axis != 0u) {
        uint vx = uint(norm.x * 8.0);
        uvec2 vb = hdr.v_bands[vx];
        float ycov = 0.0;
        float ywgt = 0.0;

        for (uint i = 0u; i < vb.y; ++i) {
            CurveData c = curves[band_indices[vb.x + i]];
            // 交换 x/y 复用水平求根公式
            vec2 p0 = (c.p01.xy - in_em).yx;
            vec2 p1 = (c.p01.zw - in_em).yx;
            vec2 p2 = (c.p2.xy  - in_em).yx;

            uint code = calc_root_code(p0.y, p1.y, p2.y);
            if (code != 0u) {
                vec2 r = solve_horiz_poly(p0, p1, p2) * pixels_per_em.y;
                if ((code & 1u) != 0u) {
                    ycov -= clamp(r.x + 0.5, 0.0, 1.0);
                    ywgt = max(ywgt, clamp(1.0 - abs(r.x) * 2.0, 0.0, 1.0));
                }
                if ((code & 2u) != 0u) {
                    ycov += clamp(r.y + 0.5, 0.0, 1.0);
                    ywgt = max(ywgt, clamp(1.0 - abs(r.y) * 2.0, 0.0, 1.0));
                }
            }
        }

        float w_sum = max(xwgt + ywgt, 1e-4);
        coverage = max(abs(xcov * xwgt + ycov * ywgt) / w_sum, min(abs(xcov), abs(ycov)));
        coverage = clamp(coverage, 0.0, 1.0);
    }

    if (coverage <= 0.001) {
        discard;
    }
    float a = pow(coverage, pc.alpha_gamma) * in_color.a;
    out_frag = vec4(in_color.rgb, a);
}
