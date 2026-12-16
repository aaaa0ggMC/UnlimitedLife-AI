#version 450
// ============================================================================
// AGE0 Builtin Default 3D Object Fragment Shader (Clustered Forward+ + Spec)
// ============================================================================
// [自定义着色器接入规范]
// - Specialization Constant (constant_id = 0):
//     uint kLightingMode:
//       0 = Unlit      （无光照法线/半球着色，驱动编译期 DCE 裁除光照循环）
//       1 = BlinnPhong （方向光 + Clustered 局部点/聚光灯 + 镜面高光）
//       2 = Pbr        （Cook-Torrance GGX PBR + ACES 色调映射）
// - Descriptor Set 0（与 cluster_cull.comp 共享同一布局）：
//     binding = 0 (UBO,  std140): SceneLightHeader
//     binding = 1 (SSBO, std430): GpuLocalLight[]（最多 1024 盏局部光）
//     binding = 2 (SSBO, std430): uint cluster_counts[3456]
//     binding = 3 (SSBO, std430): uint cluster_indices[3456 * 64]
// - 顶点输出 / 片元输入：
//     location = 0: vec3 v_world_pos
//     location = 1: vec3 v_world_normal
//     location = 2: vec2 v_uv
//     location = 3: vec4 v_world_tangent
// - 输出：
//     location = 0: vec4 out_color
// ============================================================================

layout(constant_id = 0) const uint kLightingMode = 0u;

struct GpuLocalLight {
    vec4 pos_range;       // xyz = world pos, w = range
    vec4 color_intensity; // rgb = color, w = intensity
    vec4 dir_inner;       // xyz = spot forward dir, w = cos(inner) (<= -1.5 => PointLight)
    vec4 outer_pad;       // x = cos(outer)
};

layout(set = 0, binding = 0, std140) uniform SceneLightHeader {
    mat4  view_matrix;
    mat4  inv_proj_matrix;
    vec4  camera_pos_count;        // xyz = world camera pos, w = float(local_light_count)
    vec4  dir_direction_intensity; // xyz = normalized dir toward light, w = intensity
    vec4  dir_color_pad;           // rgb = dir color
    vec4  ambient_color_pad;       // rgb = hemisphere ambient color
    vec4  material_base_color;     // rgba = default albedo
    vec4  material_pbr;            // x = metallic, y = roughness, z = specular, w = shininess
    vec4  cluster_params;          // x = z_near, y = z_far, z = log(z_far/z_near), w = is_ortho
    uvec4 cluster_dims;            // x = dim_x, y = dim_y, z = dim_z, w = max_lights_per_cluster
    vec4  viewport_size;           // x = w, y = h, z = 1/w, w = 1/h
} ubo;

layout(set = 0, binding = 1, std430) readonly buffer LocalLightBuffer {
    GpuLocalLight lights[];
} light_buf;

layout(set = 0, binding = 2, std430) readonly buffer ClusterCountBuffer {
    uint counts[];
} cluster_counts;

layout(set = 0, binding = 3, std430) readonly buffer ClusterIndexBuffer {
    uint indices[];
} cluster_indices;

layout(location = 0) in vec3 v_world_pos;
layout(location = 1) in vec3 v_world_normal;
layout(location = 2) in vec2 v_uv;
layout(location = 3) in vec4 v_world_tangent;

layout(location = 0) out vec4 out_color;

const float kPi = 3.14159265;

float dist_attenuation(float dist, float range) {
    float r = max(range, 0.001);
    float ratio = clamp(1.0 - pow(dist / r, 4.0), 0.0, 1.0);
    return (ratio * ratio) / (dist * dist + 1.0);
}

float spot_attenuation(vec3 light_to_frag, vec3 spot_dir, float cos_inner, float cos_outer) {
    if (cos_inner <= -1.5) return 1.0; // PointLight
    float theta = dot(normalize(light_to_frag), normalize(spot_dir));
    float eps   = max(cos_inner - cos_outer, 0.0001);
    return clamp((theta - cos_outer) / eps, 0.0, 1.0);
}

float ggx_distribution(vec3 N, vec3 H, float roughness) {
    float a  = roughness * roughness;
    float a2 = a * a;
    float ndh = max(dot(N, H), 0.0);
    float denom = ndh * ndh * (a2 - 1.0) + 1.0;
    return a2 / max(kPi * denom * denom, 0.00001);
}

float geom_schlick_ggx(float ndx, float k) {
    return ndx / max(ndx * (1.0 - k) + k, 0.00001);
}

float geom_smith(vec3 N, vec3 V, vec3 L, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) * 0.125;
    return geom_schlick_ggx(max(dot(N, V), 0.0), k)
         * geom_schlick_ggx(max(dot(N, L), 0.0), k);
}

vec3 fresnel_schlick(float cos_theta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cos_theta, 0.0, 1.0), 5.0);
}

vec3 eval_pbr(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 albedo, float metallic, float roughness, vec3 F0) {
    float ndl = max(dot(N, L), 0.0);
    if (ndl <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float D = ggx_distribution(N, H, roughness);
    float G = geom_smith(N, V, L, roughness);
    vec3  F = fresnel_schlick(max(dot(H, V), 0.0), F0);

    vec3 spec = (D * G * F) / max(4.0 * max(dot(N, V), 0.0) * ndl, 0.0001);
    vec3 kD   = (vec3(1.0) - F) * (1.0 - metallic);
    return (kD * albedo / kPi + spec) * radiance * ndl;
}

vec3 eval_blinn_phong(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 albedo, float spec_strength, float shininess) {
    float ndl = max(dot(N, L), 0.0);
    if (ndl <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float spec = pow(max(dot(N, H), 0.0), shininess) * spec_strength;
    return (albedo * ndl + vec3(spec)) * radiance;
}

vec3 aces_tonemap(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

uint compute_cluster_index() {
    uint dim_x = ubo.cluster_dims.x;
    uint dim_y = ubo.cluster_dims.y;
    uint dim_z = ubo.cluster_dims.z;

    uint tx = clamp(uint(gl_FragCoord.x * ubo.viewport_size.z * float(dim_x)), 0u, dim_x - 1u);
    uint ty = clamp(uint(gl_FragCoord.y * ubo.viewport_size.w * float(dim_y)), 0u, dim_y - 1u);

    vec3 view_pos = (ubo.view_matrix * vec4(v_world_pos, 1.0)).xyz;
    float view_depth = -view_pos.z;
    float z_near = max(ubo.cluster_params.x, 1e-4);
    float z_far  = max(ubo.cluster_params.y, z_near + 1e-3);

    float z_norm;
    if (ubo.cluster_params.w > 0.5) {
        z_norm = (view_depth - z_near) / (z_far - z_near);
    } else {
        float denom = max(ubo.cluster_params.z, 1e-4);
        z_norm = log(max(view_depth, z_near) / z_near) / denom;
    }
    uint tz = clamp(uint(clamp(z_norm, 0.0, 0.9999) * float(dim_z)), 0u, dim_z - 1u);
    return tz * (dim_x * dim_y) + ty * dim_x + tx;
}

void main() {
    vec3 N = normalize(v_world_normal);
    if (!gl_FrontFacing) N = -N;

    // 保留 v_world_tangent 绑定消费，避免无切线贴图路径触发未使用位置警告
    float tangent_keep = v_world_tangent.w * 0.0;

    // Mode 0: Unlit（驱动按 specialization constant 静态裁除所有光照与 Cluster 查询代码）
    if (kLightingMode == 0u) {
        vec3 base = mix(vec3(0.45, 0.55, 0.68), vec3(0.92, 0.90, 0.85), N.y * 0.5 + 0.5);
        vec3 normal_tint = N * 0.12;
        out_color = vec4(clamp(base + normal_tint + tangent_keep, 0.0, 1.0), 1.0);
        return;
    }

    vec3 V = normalize(ubo.camera_pos_count.xyz - v_world_pos);
    vec3 albedo = ubo.material_base_color.rgb;
    float metallic  = clamp(ubo.material_pbr.x, 0.0, 1.0);
    float roughness = clamp(ubo.material_pbr.y, 0.05, 1.0);
    float spec_str  = ubo.material_pbr.z;
    float shininess = max(ubo.material_pbr.w, 1.0);
    vec3  F0        = mix(vec3(0.04), albedo, metallic);

    // 半球环境光
    vec3 ambient = ubo.ambient_color_pad.rgb * albedo * (0.45 + 0.55 * (N.y * 0.5 + 0.5));
    vec3 Lo = vec3(0.0);

    // 1. 主方向光
    if (ubo.dir_direction_intensity.w > 0.0) {
        vec3 L = normalize(ubo.dir_direction_intensity.xyz);
        vec3 rad = ubo.dir_color_pad.rgb * ubo.dir_direction_intensity.w;
        if (kLightingMode == 1u) {
            Lo += eval_blinn_phong(N, V, L, rad, albedo, spec_str, shininess);
        } else {
            Lo += eval_pbr(N, V, L, rad, albedo, metallic, roughness, F0);
        }
    }

    // 2. Clustered Forward+ 局部光源（Point / Spot / RectArea，仅遍历当前视锥簇裁出的有效光源）
    uint total_lights = uint(max(ubo.camera_pos_count.w, 0.0) + 0.5);
    if (total_lights > 0u) {
        uint cluster_idx = compute_cluster_index();
        uint cluster_light_count = min(cluster_counts.counts[cluster_idx], ubo.cluster_dims.w);
        uint base_offset = cluster_idx * ubo.cluster_dims.w;

        for (uint i = 0u; i < cluster_light_count; ++i) {
            uint light_idx = cluster_indices.indices[base_offset + i];
            GpuLocalLight lg = light_buf.lights[light_idx];

            if (lg.outer_pad.w > 1.5) {
                // 矩形区域光（Rect AreaLight：Representative Point 近似）
                vec3 R = lg.dir_inner.xyz;
                vec3 U = lg.outer_pad.xyz;
                float hw = max(length(R), 0.0001);
                float hh = max(length(U), 0.0001);
                vec3 r_dir = R / hw;
                vec3 u_dir = U / hh;
                vec3 area_n = normalize(cross(u_dir, r_dir)); // 沿本地 -Z 发光，与 look_at 一致

                vec3 rel = v_world_pos - lg.pos_range.xyz;
                float cx = clamp(dot(rel, r_dir), -hw, hw);
                float cy = clamp(dot(rel, u_dir), -hh, hh);
                vec3 closest_pt = lg.pos_range.xyz + r_dir * cx + u_dir * cy;

                vec3 to_closest = closest_pt - v_world_pos;
                float dist = length(to_closest);
                if (dist >= lg.pos_range.w || dist < 0.0001) continue;

                vec3 L_diff = to_closest / dist;
                float emit_cos = dot(area_n, -L_diff);
                if (lg.dir_inner.w > 0.5) emit_cos = abs(emit_cos);
                if (emit_cos <= 0.001) continue;

                // 反射射线与区域光平面求交并钳位至矩形内，获取镜面代表点
                vec3 refl = reflect(-V, N);
                float denom = dot(refl, area_n);
                vec3 spec_pt = closest_pt;
                if (abs(denom) > 0.0001) {
                    float t = dot(lg.pos_range.xyz - v_world_pos, area_n) / denom;
                    if (t > 0.0) {
                        vec3 hit = v_world_pos + refl * t - lg.pos_range.xyz;
                        float sx = clamp(dot(hit, r_dir), -hw, hw);
                        float sy = clamp(dot(hit, u_dir), -hh, hh);
                        spec_pt = lg.pos_range.xyz + r_dir * sx + u_dir * sy;
                    }
                }
                vec3 to_spec = spec_pt - v_world_pos;
                float spec_dist = max(length(to_spec), 0.0001);
                vec3 L_spec = to_spec / spec_dist;

                float area_radius = 0.5 * (hw + hh);
                float atten = dist_attenuation(dist, lg.pos_range.w) * emit_cos;
                vec3 rad = lg.color_intensity.rgb * (lg.color_intensity.w * atten);

                if (kLightingMode == 1u) {
                    float ndl = max(dot(N, L_diff), 0.0);
                    vec3 H = normalize(V + L_spec);
                    float spec = pow(max(dot(N, H), 0.0), max(shininess * 0.65, 1.0)) * spec_str;
                    Lo += (albedo * ndl + vec3(spec)) * rad;
                } else {
                    float rough_area = clamp(roughness + area_radius / (2.0 * spec_dist + 0.5), 0.06, 1.0);
                    float ndl_d = max(dot(N, L_diff), 0.0);
                    float ndl_s = max(dot(N, L_spec), 0.0);
                    vec3 H = normalize(V + L_spec);
                    float D = ggx_distribution(N, H, rough_area);
                    float G = geom_smith(N, V, L_spec, rough_area);
                    vec3  F = fresnel_schlick(max(dot(H, V), 0.0), F0);
                    vec3 spec = (D * G * F) / max(4.0 * max(dot(N, V), 0.0) * max(ndl_s, 0.001), 0.0001);
                    vec3 kD   = (vec3(1.0) - F) * (1.0 - metallic);
                    Lo += (kD * albedo / kPi * ndl_d + spec * ndl_s) * rad;
                }
                continue;
            }

            // 点光源（outer_pad.w < 0.5）与聚光灯（0.5 < outer_pad.w < 1.5）
            vec3 to_light = lg.pos_range.xyz - v_world_pos;
            float dist = length(to_light);
            if (dist >= lg.pos_range.w || dist < 0.0001) continue;

            vec3 L = to_light / dist;
            float atten = dist_attenuation(dist, lg.pos_range.w)
                        * spot_attenuation(-to_light, lg.dir_inner.xyz, lg.dir_inner.w, lg.outer_pad.x);
            if (atten <= 0.0001) continue;

            vec3 rad = lg.color_intensity.rgb * (lg.color_intensity.w * atten);
            if (kLightingMode == 1u) {
                Lo += eval_blinn_phong(N, V, L, rad, albedo, spec_str, shininess);
            } else {
                Lo += eval_pbr(N, V, L, rad, albedo, metallic, roughness, F0);
            }
        }
    }

    vec3 color = ambient + Lo + tangent_keep;
    if (kLightingMode == 2u) {
        color = aces_tonemap(color);
        color = pow(color, vec3(1.0 / 2.2));
    } else {
        color = clamp(color, 0.0, 1.0);
    }
    out_color = vec4(color, ubo.material_base_color.a);
}
