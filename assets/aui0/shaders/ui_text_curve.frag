#version 450

// Slug-style GPU Analytic Quadratic Bezier Fragment Shader (Instanced 默认版)
struct CurveData {
    vec4 p0_p1; // xy = p0, zw = p1
    vec4 p2_pad; // xy = p2
};

struct GlyphHeader {
    vec4 bbox; // min.x, min.y, max.x, max.y
    uint hband_offset;
    uint vband_offset;
    uint band_count;
    uint pad;
};

layout(std430, set = 0, binding = 0) readonly buffer CurveBuffer {
    CurveData curves[];
};

layout(std430, set = 0, binding = 1) readonly buffer BandIndexBuffer {
    uint band_data[];
};

layout(std430, set = 0, binding = 2) readonly buffer GlyphHeaderBuffer {
    GlyphHeader headers[];
};

layout(push_constant) uniform PushConstants {
    vec2  inv_viewport;
    vec2  offset;
    float zoom;
    float alpha_gamma;
    float dual_axis;
    float param2;
    vec2  mask_origin;
    vec2  mask_size;
    vec2  mask_cs;
} pc;

layout(location = 0) in vec2       v_coord;
layout(location = 1) in vec4       v_color;
layout(location = 2) flat in uint  v_resource_id;
layout(location = 3) flat in float v_bold_weight;
layout(location = 4) in vec2       v_screen;

layout(location = 0) out vec4 out_color;

uint calc_root_code(float y0, float y1, float y2) {
    // 严格按 < 0.0 判定，避免 IEEE-754 -0.0 与 +0.0 在相邻曲线端点处产生水平裂缝
    uint i0 = (y0 < 0.0) ? 1u : 0u;
    uint i1 = (y1 < 0.0) ? 1u : 0u;
    uint i2 = (y2 < 0.0) ? 1u : 0u;
    uint shift = (i2 * 4u) | (i1 * 2u) | i0;
    return (0x2E74u >> (shift * 2u)) & 3u;
}

vec2 solve_horiz_poly(vec2 p0, vec2 p1, vec2 p2) {
    vec2 a = p0 - 2.0 * p1 + p2;
    vec2 b = p0 - p1;

    float t1, t2;
    if (abs(a.y) < 1e-4) {
        t1 = (abs(b.y) > 1e-6) ? (0.5 * p0.y / b.y) : 0.0;
        t2 = t1;
    } else {
        float ra = 1.0 / a.y;
        float d = sqrt(max(b.y * b.y - a.y * p0.y, 0.0));
        // p'(t) = 2*a*t - 2*b: t1=(b+d)/a 对应上升穿越 (p'>0, bit0), t2=(b-d)/a 对应下降穿越 (p'<0, bit1)
        t1 = (b.y + d) * ra;
        t2 = (b.y - d) * ra;
    }

    return vec2(
        (a.x * t1 - 2.0 * b.x) * t1 + p0.x,
        (a.x * t2 - 2.0 * b.x) * t2 + p0.x
    );
}

vec2 solve_vert_poly(vec2 p0, vec2 p1, vec2 p2) {
    vec2 a = p0 - 2.0 * p1 + p2;
    vec2 b = p0 - p1;

    float t1, t2;
    if (abs(a.x) < 1e-4) {
        t1 = (abs(b.x) > 1e-6) ? (0.5 * p0.x / b.x) : 0.0;
        t2 = t1;
    } else {
        float ra = 1.0 / a.x;
        float d = sqrt(max(b.x * b.x - a.x * p0.x, 0.0));
        t1 = (b.x + d) * ra;
        t2 = (b.x - d) * ra;
    }

    return vec2(
        (a.y * t1 - 2.0 * b.y) * t1 + p0.y,
        (a.y * t2 - 2.0 * b.y) * t2 + p0.y
    );
}

void main() {
    if (pc.mask_size.x > 0.0) {
        vec2 rel = v_screen - pc.mask_origin;
        vec2 mq = vec2(pc.mask_cs.x * rel.x + pc.mask_cs.y * rel.y,
                       pc.mask_cs.x * rel.y - pc.mask_cs.y * rel.x);
        if (mq.x < 0.0 || mq.y < 0.0 || mq.x >= pc.mask_size.x || mq.y >= pc.mask_size.y) discard;
    }
    GlyphHeader hdr = headers[v_resource_id];
    vec2 p = v_coord;
    vec2 bbox_size = max(hdr.bbox.zw - hdr.bbox.xy, vec2(1e-5));
    vec2 norm = clamp((p - hdr.bbox.xy) / bbox_size, vec2(0.0), vec2(0.9999));

    uint bc = hdr.band_count;
    uint h_idx = min(uint(norm.y * float(bc)), bc - 1u);

    vec2 em_per_px = max(fwidth(p), vec2(1e-5));
    vec2 px_per_em = 1.0 / em_per_px;

    // 水平射线覆盖率
    uint h_meta = hdr.hband_offset + h_idx * 2u;
    uint h_start = band_data[h_meta];
    uint h_count = band_data[h_meta + 1u];

    float xcov = 0.0;
    float xwgt = 0.0;
    for (uint i = 0u; i < h_count; ++i) {
        CurveData c = curves[band_data[h_start + i]];
        vec2 p0 = c.p0_p1.xy - p;
        vec2 p1 = c.p0_p1.zw - p;
        vec2 p2 = c.p2_pad.xy - p;

        if (max(max(p0.x, p1.x), p2.x) * px_per_em.x < -0.5) continue;

        uint code = calc_root_code(p0.y, p1.y, p2.y);
        if (code != 0u) {
            vec2 r = solve_horiz_poly(p0, p1, p2) * px_per_em.x;
            if ((code & 1u) != 0u) {
                xcov += clamp(r.x + 0.5, 0.0, 1.0);
                xwgt = max(xwgt, clamp(1.0 - abs(r.x) * 2.0, 0.0, 1.0));
            }
            if (code > 1u) {
                xcov -= clamp(r.y + 0.5, 0.0, 1.0);
                xwgt = max(xwgt, clamp(1.0 - abs(r.y) * 2.0, 0.0, 1.0));
            }
        }
    }

    float cov = clamp(abs(xcov), 0.0, 1.0);

    if (pc.dual_axis > 0.5) {
        uint v_idx = min(uint(norm.x * float(bc)), bc - 1u);
        uint v_meta = hdr.vband_offset + v_idx * 2u;
        uint v_start = band_data[v_meta];
        uint v_count = band_data[v_meta + 1u];

        float ycov = 0.0;
        float ywgt = 0.0;
        for (uint i = 0u; i < v_count; ++i) {
            CurveData c = curves[band_data[v_start + i]];
            vec2 p0 = c.p0_p1.xy - p;
            vec2 p1 = c.p0_p1.zw - p;
            vec2 p2 = c.p2_pad.xy - p;

            if (max(max(p0.y, p1.y), p2.y) * px_per_em.y < -0.5) continue;

            uint code = calc_root_code(p0.x, p1.x, p2.x);
            if (code != 0u) {
                vec2 r = solve_vert_poly(p0, p1, p2) * px_per_em.y;
                if ((code & 1u) != 0u) {
                    ycov -= clamp(r.x + 0.5, 0.0, 1.0);
                    ywgt = max(ywgt, clamp(1.0 - abs(r.x) * 2.0, 0.0, 1.0));
                }
                if (code > 1u) {
                    ycov += clamp(r.y + 0.5, 0.0, 1.0);
                    ywgt = max(ywgt, clamp(1.0 - abs(r.y) * 2.0, 0.0, 1.0));
                }
            }
        }
        float wsum = xwgt + ywgt;
        if (wsum > 1e-4) {
            cov = clamp(abs(xcov * xwgt + ycov * ywgt) / wsum, 0.0, 1.0);
        } else {
            cov = clamp(0.5 * (abs(xcov) + abs(ycov)), 0.0, 1.0);
        }
    }

    if (cov <= 0.002) discard;
    float gamma = max(pc.alpha_gamma - v_bold_weight * 0.5, 0.05);
    cov = pow(cov, gamma);
    out_color = vec4(v_color.rgb, v_color.a * cov);
}
