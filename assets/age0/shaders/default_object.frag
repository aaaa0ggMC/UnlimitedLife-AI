#version 450
// ============================================================================
// AGE0 Builtin Default 3D Object Fragment Shader
// (Clustered Forward+ + Per-Entity Material SSBO + Cached PCF Shadow Atlas)
// ============================================================================
// - Specialization Constants:
//     constant_id = 0: uint kLightingMode    (0=Unlit, 1=BlinnPhong, 2=Pbr)
//     constant_id = 1: uint kEnableShadows   (0=Shadows Off DCE, 1=3x3 PCF Atlas)
//     constant_id = 2: uint kApplySrgbEncode (0=Linear output for sRGB target, 1=Gamma 1/2.2 for UNORM)
// - Descriptor Set 0（与 cluster_cull.comp 共用前 4 个绑定）：
//     binding = 0 (UBO,  std140): SceneLightHeader
//     binding = 1 (SSBO, std430): GpuLocalLight[1024]（Point / Spot / RectArea）
//     binding = 2 (SSBO, std430): uint cluster_counts[3456]
//     binding = 3 (SSBO, std430): uint cluster_indices[3456 * 64]
//     binding = 4 (SSBO, std430): GpuMaterialData[2048]（按 v_material_index 索引）
//     binding = 5 (SSBO, std430): GpuShadowTile[16]（Shadow Atlas 投影矩阵与 UV 块）
//     binding = 6 (CombinedImageSampler): sampler2DShadow u_shadow_atlas
// ============================================================================

layout(constant_id = 0) const uint kLightingMode    = 0u;
layout(constant_id = 1) const uint kEnableShadows   = 1u;
layout(constant_id = 2) const uint kApplySrgbEncode = 1u;

struct GpuLocalLight {
    vec4 pos_range;       // xyz = world pos, w = range
    vec4 color_intensity; // rgb = color, w = intensity
    vec4 dir_inner;       // Point: w=-2; Spot: xyz=fwd, w=cos(in); Area: xyz=half_right, w=two_sided
    vec4 outer_pad;       // Point: y=shadow_tile, w=0; Spot: x=cos(out), y=shadow_tile, w=1; Area: xyz=half_up, w=2 or 3+tile
};

struct GpuMaterialData {
    vec4 base_color; // rgba
    vec4 emissive;   // rgb = emissive color * strength, a = receive_shadow (0 or 1)
    vec4 pbr_params; // x = metallic, y = roughness, z = specular, w = shininess
    vec4 extra;      // x = checker_scale (>0 启用建筑石砖棋盘), yzw = reserved
};

struct GpuShadowTile {
    mat4 light_vp;      // World -> Light Clip (Vulkan Z in [0, 1])
    vec4 atlas_uv_rect; // xy = tile_uv_min, zw = tile_uv_size
    vec4 params;        // x = depth_bias, y = inv_atlas_size, z = active (>0.5), w = pad
    vec4 point_origin_face_size; // xyz = cached light position, w = face size in pixels
};

layout(set = 0, binding = 0, std140) uniform SceneLightHeader {
    mat4  view_matrix;
    mat4  inv_proj_matrix;
    vec4  camera_pos_count;        // xyz = world camera pos, w = float(local_light_count)
    vec4  dir_direction_intensity; // xyz = normalized dir toward light, w = intensity
    vec4  dir_color_pad;           // rgb = dir color, w = dir_shadow_tile_index (<0 无阴影)
    vec4  ambient_color_pad;       // rgb = hemisphere ambient color
    vec4  material_base_color;     // rgba = fallback albedo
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

layout(set = 0, binding = 4, std430) readonly buffer MaterialBuffer {
    GpuMaterialData materials[];
} mat_buf;

layout(set = 0, binding = 5, std430) readonly buffer ShadowTileBuffer {
    GpuShadowTile tiles[];
} shadow_buf;

layout(set = 0, binding = 6) uniform sampler2DShadow u_shadow_atlas;
#ifdef AGE0_ALBEDO_MAP
layout(set = 0, binding = 7) uniform sampler2D u_albedo;
#endif

layout(location = 0) in vec3 v_world_pos;
layout(location = 1) in vec3 v_world_normal;
layout(location = 2) in vec2 v_uv;
layout(location = 3) in vec4 v_world_tangent;
layout(location = 4) flat in uint v_material_index;

layout(location = 0) out vec4 out_color;

const float kPi = 3.14159265;

vec3 safe_normalize(vec3 v, vec3 fallback) {
    float len2 = dot(v, v);
    return (len2 > 1e-12) ? (v * inversesqrt(len2)) : fallback;
}

float dist_attenuation(float dist, float range) {
    float r = max(range, 0.001);
    float ratio = clamp(1.0 - pow(dist / r, 4.0), 0.0, 1.0);
    return (ratio * ratio) / (dist * dist + 1.0);
}

float spot_attenuation(vec3 light_to_frag, vec3 spot_dir, float cos_inner, float cos_outer) {
    if (cos_inner <= -1.5) return 1.0; // PointLight
    float l2f_len2 = dot(light_to_frag, light_to_frag);
    float dir_len2 = dot(spot_dir, spot_dir);
    if (l2f_len2 <= 1e-12 || dir_len2 <= 1e-12) return 0.0;
    float c_in  = clamp(cos_inner, -1.0, 1.0);
    float c_out = clamp(cos_outer, -1.0, 1.0);
    float hi    = max(c_in, c_out);
    float lo    = min(c_in, c_out);
    float theta = dot(light_to_frag * inversesqrt(l2f_len2), spot_dir * inversesqrt(dir_len2));
    float eps   = max(hi - lo, 0.0001);
    return clamp((theta - lo) / eps, 0.0, 1.0);
}

// 主轴选面，变换到与 shadow_atlas.cpp 六个 lookAt 相同的视图空间。
float sample_point_shadow(GpuShadowTile tile, vec3 world_pos) {
    vec3 d = world_pos - tile.point_origin_face_size.xyz;
    vec3 a = abs(d);
    int face;
    vec3 p;
    if (a.x >= a.y && a.x >= a.z) {
        face = d.x >= 0.0 ? 0 : 1;
        p = vec3(d.x >= 0.0 ? -d.z : d.z, -d.y, -a.x);
    } else if (a.y >= a.z) {
        face = d.y >= 0.0 ? 2 : 3;
        p = vec3(d.x, d.y >= 0.0 ? d.z : -d.z, -a.y);
    } else {
        face = d.z >= 0.0 ? 4 : 5;
        p = vec3(d.z >= 0.0 ? d.x : -d.x, -d.y, -a.z);
    }
    vec4 clip = tile.light_vp * vec4(p, 1.0);
    if (clip.z <= 0.0 || clip.z >= clip.w) return 1.0;
    // 透视深度非线性，先在世界单位下偏移再投影，避免远处阴影脱离物体。
    float z = min(p.z + max(tile.params.x, 0.0), -0.00001);
    float ref = max(0.0, (tile.light_vp[2].z * z + tile.light_vp[3].z) / -z);
    vec2 cell = vec2(face % 3, face / 3);
    float texel = tile.params.y;
    vec2 uv = tile.atlas_uv_rect.xy + (cell + clip.xy / clip.w * 0.5 + 0.5)
            * (tile.point_origin_face_size.w * texel);
    // 两像素重叠区覆盖整个滤波核，边界不会采到相邻面或 Tile。
    vec2 h = vec2(0.5, 0.5) * texel;
    return 0.25 * (texture(u_shadow_atlas, vec3(uv + h, ref))
                 + texture(u_shadow_atlas, vec3(uv - h, ref))
                 + texture(u_shadow_atlas, vec3(uv + vec2(h.x, -h.y), ref))
                 + texture(u_shadow_atlas, vec3(uv + vec2(-h.x, h.y), ref)));
}

float sample_shadow_tile(int tile_idx, vec3 world_pos) {
    if (kEnableShadows == 0u || tile_idx < 0 || tile_idx >= 16) return 1.0;
    GpuShadowTile tile = shadow_buf.tiles[tile_idx];
    if (tile.params.z < 0.5) return 1.0;
    if (tile.point_origin_face_size.w > 0.0) return sample_point_shadow(tile, world_pos);

    // P1-18: 阴影深度 Pass 已启用硬件 constant/slope depth bias，此处仅应用每光源可调 receiver bias，
    // 不再叠加固定世界空间 normal offset 与二次 slope 乘数，避免小场景漏光/阴影漂移。
    vec4 clip = tile.light_vp * vec4(world_pos, 1.0);
    if (clip.w <= 0.0001) return 1.0;

    vec3 ndc = clip.xyz / clip.w;
    vec2 tile_uv = ndc.xy * 0.5 + 0.5;
    float depth  = ndc.z;

    if (tile_uv.x <= 0.002 || tile_uv.x >= 0.998 || tile_uv.y <= 0.002 || tile_uv.y >= 0.998 || depth <= 0.0 || depth >= 1.0) {
        return 1.0;
    }

    float bias = max(tile.params.x, 0.0);
    float ref_depth = clamp(depth - bias, 0.0, 1.0);
    vec2 atlas_uv = tile.atlas_uv_rect.xy + tile_uv * tile.atlas_uv_rect.zw;
    vec2 uv_pad = min(vec2(tile.params.y * 1.5), tile.atlas_uv_rect.zw * 0.5);
    vec2 uv_min = tile.atlas_uv_rect.xy + uv_pad;
    vec2 uv_max = tile.atlas_uv_rect.xy + tile.atlas_uv_rect.zw - uv_pad;

    // 3x3 硬件 PCF 软阴影滤波
    float texel = tile.params.y;
    float sum = 0.0;
    for (int oy = -1; oy <= 1; ++oy) {
        for (int ox = -1; ox <= 1; ++ox) {
            vec2 suv = clamp(atlas_uv + vec2(float(ox), float(oy)) * texel, uv_min, uv_max);
            sum += texture(u_shadow_atlas, vec3(suv, ref_depth));
        }
    }
    return sum / 9.0;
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

// 无环境贴图时的摄影棚近似：冷色天幕、暖色地面和一条柔光带。
// 粗糙度控制地平线和柔光带的展宽，所有运算都在逐灯循环之外。
vec3 studio_specular(vec3 N, vec3 V, vec3 F0, float roughness) {
    vec3 R = reflect(-V, N);
    float r2 = roughness * roughness;
    float width = 0.025 + r2;
    vec3 sky = mix(vec3(0.16, 0.25, 0.42), vec3(0.85, 0.94, 1.0), max(R.y, 0.0));
    vec3 floor_light = vec3(0.22, 0.18, 0.15) * (0.25 + max(-R.y, 0.0));
    vec3 env = mix(floor_light, sky, smoothstep(-width, width, R.y));
    float strip = 1.0 - smoothstep(0.025, 0.095 + r2, abs(R.y - 0.23));
    env += vec3(1.5, 1.36, 1.2) * strip / (1.0 + 14.0 * r2);
    float grazing = pow(1.0 - clamp(dot(N, V), 0.0, 1.0), 5.0);
    vec3 F = mix(F0, max(F0, vec3(1.0 - roughness)), grazing);
    return env * F * (1.0 - 0.65 * r2);
}

vec3 eval_pbr(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 albedo, float metallic, float roughness, vec3 F0) {
    float ndl = max(dot(N, L), 0.0);
    if (ndl <= 0.0) return vec3(0.0);
    vec3 H = safe_normalize(V + L, N);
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
    vec3 H = safe_normalize(V + L, N);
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
    // P1-06: 正交投影允许负 near_z，仅透视投影钳制到正数
    bool is_ortho = (ubo.cluster_params.w > 0.5);
    float z_near  = is_ortho ? ubo.cluster_params.x : max(ubo.cluster_params.x, 1e-4);
    float z_far   = max(ubo.cluster_params.y, z_near + 1e-3);

    float z_norm;
    if (is_ortho) {
        z_norm = (view_depth - z_near) / (z_far - z_near);
    } else {
        float denom = max(ubo.cluster_params.z, 1e-4);
        z_norm = log(max(view_depth, z_near) / z_near) / denom;
    }
    uint tz = clamp(uint(clamp(z_norm, 0.0, 0.9999) * float(dim_z)), 0u, dim_z - 1u);
    return tz * (dim_x * dim_y) + ty * dim_x + tx;
}

void main() {
    vec3 N = safe_normalize(v_world_normal, vec3(0.0, 1.0, 0.0));
    if (!gl_FrontFacing) N = -N;

    float tangent_keep = v_world_tangent.w * 0.0;

    GpuMaterialData mat = mat_buf.materials[v_material_index];
    vec3 albedo = mat.base_color.rgb;
#ifdef AGE0_ALBEDO_MAP
    albedo *= texture(u_albedo, v_uv).rgb;
#endif
    float checker_scale = mat.extra.x;
    if (checker_scale > 0.001) {
        vec2 cell = floor(v_world_pos.xz * checker_scale);
        float parity = mod(cell.x + cell.y, 2.0);
        // 建筑石砖格纹与轻微缝隙线
        vec2 f = fract(v_world_pos.xz * checker_scale);
        float grout = smoothstep(0.0, 0.03, min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)));
        albedo *= mix(0.74, 1.08, parity) * mix(0.65, 1.0, grout);
    }

    // Mode 0: Unlit（驱动按 specialization constant 静态裁除所有光照、Cluster 与阴影采样代码）
    if (kLightingMode == 0u) {
        vec3 base = albedo * mix(0.58, 1.02, N.y * 0.5 + 0.5) + mat.emissive.rgb;
        out_color = vec4(clamp(base + tangent_keep, 0.0, 1.0), mat.base_color.a);
        return;
    }

    vec3 V = safe_normalize(ubo.camera_pos_count.xyz - v_world_pos, vec3(0.0, 0.0, 1.0));
    float metallic  = clamp(mat.pbr_params.x, 0.0, 1.0);
    float roughness = clamp(mat.pbr_params.y, 0.05, 1.0);
    float spec_str  = mat.pbr_params.z;
    float shininess = max(mat.pbr_params.w, 1.0);
    bool  recv_sh   = (mat.emissive.a > 0.5);
    vec3  F0        = mix(vec3(0.04), albedo, metallic);

    // 半球环境光
    vec3 ambient = ubo.ambient_color_pad.rgb * albedo * (0.45 + 0.55 * (N.y * 0.5 + 0.5));
    if (kLightingMode == 2u && ubo.ambient_color_pad.w > 0.0) {
        ambient *= 1.0 - metallic * min(ubo.ambient_color_pad.w, 1.0);
        ambient += ubo.ambient_color_pad.w * studio_specular(N, V, F0, roughness);
    }
    vec3 Lo = vec3(0.0);

    // 1. 主方向光（带 Cached PCF Shadow Atlas）
    if (ubo.dir_direction_intensity.w > 0.0) {
        vec3 L = safe_normalize(ubo.dir_direction_intensity.xyz, vec3(0.0, 1.0, 0.0));
        int dir_tile = int(floor(ubo.dir_color_pad.w + 0.5));
        float sh = recv_sh ? sample_shadow_tile(dir_tile, v_world_pos) : 1.0;
        vec3 rad = ubo.dir_color_pad.rgb * (ubo.dir_direction_intensity.w * sh);
        if (kLightingMode == 1u) {
            Lo += eval_blinn_phong(N, V, L, rad, albedo, spec_str, shininess);
        } else {
            Lo += eval_pbr(N, V, L, rad, albedo, metallic, roughness, F0);
        }
    }

    // 2. Clustered Forward+ 局部光源（Point / Spot / RectArea + 按光源独立 Shadow Tile）
    uint total_lights = uint(max(ubo.camera_pos_count.w, 0.0) + 0.5);
    if (total_lights > 0u) {
        uint cluster_idx = compute_cluster_index();
        uint cluster_light_count = min(cluster_counts.counts[cluster_idx], ubo.cluster_dims.w);
        uint base_offset = cluster_idx * ubo.cluster_dims.w;

        for (uint i = 0u; i < cluster_light_count; ++i) {
            uint light_idx = cluster_indices.indices[base_offset + i];
            if (light_idx >= total_lights) continue;
            GpuLocalLight lg = light_buf.lights[light_idx];
            if (lg.color_intensity.w <= 0.0 || lg.pos_range.w <= 0.0) continue;

            if (lg.outer_pad.w > 1.5) {
                // 矩形区域光（Rect AreaLight：Representative Point 近似 + 可选阴影块）
                // P1-17: 防护零长度轴与非正交/共线退化（Gram-Schmidt 正交化）
                vec3 R = lg.dir_inner.xyz;
                vec3 U = lg.outer_pad.xyz;
                float hw2 = dot(R, R);
                float hh2 = dot(U, U);
                if (hw2 <= 1e-8 || hh2 <= 1e-8) continue;
                float hw = sqrt(hw2);
                float hh = sqrt(hh2);
                vec3 r_dir = R / hw;
                vec3 u_raw = U / hh;
                vec3 u_ortho = u_raw - r_dir * dot(u_raw, r_dir);
                float uo2 = dot(u_ortho, u_ortho);
                if (uo2 <= 1e-8) continue;
                vec3 u_dir = u_ortho * inversesqrt(uo2);
                vec3 area_n = normalize(cross(u_dir, r_dir));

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

                int area_tile = int(floor(lg.outer_pad.w + 0.5)) - 3;
                float sh = recv_sh ? sample_shadow_tile(area_tile, v_world_pos) : 1.0;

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
                float atten = dist_attenuation(dist, lg.pos_range.w) * emit_cos * sh;
                vec3 rad = lg.color_intensity.rgb * (lg.color_intensity.w * atten);

                if (kLightingMode == 1u) {
                    float ndl_d = max(dot(N, L_diff), 0.0);
                    float ndl_s = max(dot(N, L_spec), 0.0);
                    vec3 H = safe_normalize(V + L_spec, N);
                    float spec = (ndl_s > 0.0)
                        ? pow(max(dot(N, H), 0.0), max(shininess * 0.65, 1.0)) * spec_str
                        : 0.0;
                    Lo += (albedo * ndl_d + vec3(spec)) * rad;
                } else {
                    float rough_area = clamp(roughness + area_radius / (2.0 * spec_dist + 0.5), 0.06, 1.0);
                    float ndl_d = max(dot(N, L_diff), 0.0);
                    float ndl_s = max(dot(N, L_spec), 0.0);
                    vec3 H = safe_normalize(V + L_spec, N);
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

            float sh = 1.0;
            if (recv_sh && lg.outer_pad.y >= 0.0 && dot(N, L) > 0.0) {
                int local_tile = int(floor(lg.outer_pad.y + 0.5));
                sh = sample_shadow_tile(local_tile, v_world_pos);
            }

            vec3 rad = lg.color_intensity.rgb * (lg.color_intensity.w * atten * sh);
            if (kLightingMode == 1u) {
                Lo += eval_blinn_phong(N, V, L, rad, albedo, spec_str, shininess);
            } else {
                Lo += eval_pbr(N, V, L, rad, albedo, metallic, roughness, F0);
            }
        }
    }

    vec3 color = ambient + Lo + mat.emissive.rgb + tangent_keep;
    if (kLightingMode == 2u) {
        color = aces_tonemap(color);
        if (kApplySrgbEncode != 0u) {
            color = pow(color, vec3(1.0 / 2.2));
        }
    } else {
        color = clamp(color, 0.0, 1.0);
    }
    out_color = vec4(color, mat.base_color.a);
}
