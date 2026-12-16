#version 450

// ============================================================================
// AGE0 默认 3D 物体片元着色器（Vulkan Specialization Constants 编译期特化）
//
// 特化常量规范（由 Context::ObjectPipelineCache 经 VkSpecializationInfo 注入）：
//   layout(constant_id = 0) const uint kLightingMode:
//       0 = Unlit      （驱动编译期 DCE 裁除全部光照循环，零额外开销）
//       1 = BlinnPhong （方向光 + 最多 16 盏点/聚光灯 + 半程向量高光）
//       2 = PBR (GGX)  （Cook-Torrance GGX PBR + ACES 色调映射）
//
// 描述符集规范（set = 0, binding = 0, std140 UBO，仅 kLightingMode != 0 生效）：
//   SceneLightUbo（由 RenderTarget / Scene::draw 每帧自动采集光源并上传）
//
// 输出规范：
//   layout(location = 0) out vec4 out_color; // 写入 RenderTarget 主颜色附件 0
// ============================================================================

layout(constant_id = 0) const uint kLightingMode = 0u;

layout(set = 0, binding = 0, std140) uniform SceneLightUbo {
    vec4 camera_pos_count;       // xyz = camera world pos, w = local light count (0..16)
    vec4 dir_direction_intensity;// xyz = normalized dir to light, w = intensity
    vec4 dir_color_pad;          // rgb = directional light color
    vec4 ambient_color_pad;      // rgb = ambient color
    vec4 material_base_color;    // rgb = base albedo
    vec4 material_pbr;           // x = metallic, y = roughness, z = specular, w = shininess
    vec4 local_pos_range[16];    // xyz = world pos, w = range
    vec4 local_color_intensity[16]; // rgb = color, a = intensity
    vec4 local_dir_inner[16];    // xyz = spot forward dir, w = cos(inner) (<= -1.5 => PointLight)
    vec4 local_outer_pad[16];    // x = cos(outer)
} ubo;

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
    return a2 / max(kPi * denom * denom, 1e-6);
}

float geom_schlick_ggx(float ndv, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return ndv / max(ndv * (1.0 - k) + k, 1e-6);
}

float geom_smith(vec3 N, vec3 V, vec3 L, float roughness) {
    return geom_schlick_ggx(max(dot(N, V), 0.0), roughness)
         * geom_schlick_ggx(max(dot(N, L), 0.0), roughness);
}

vec3 fresnel_schlick(float cos_theta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cos_theta, 0.0, 1.0), 5.0);
}

vec3 eval_pbr_light(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 albedo, float metallic, float roughness, vec3 F0) {
    float ndl = max(dot(N, L), 0.0);
    if (ndl <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float NDF = ggx_distribution(N, H, roughness);
    float G   = geom_smith(N, V, L, roughness);
    vec3  F   = fresnel_schlick(max(dot(H, V), 0.0), F0);

    vec3 num   = NDF * G * F;
    float den  = 4.0 * max(dot(N, V), 0.0) * ndl + 0.0001;
    vec3 spec  = num / den;
    vec3 kD    = (vec3(1.0) - F) * (1.0 - metallic);
    return (kD * albedo / kPi + spec) * radiance * ndl;
}

vec3 eval_blinn_light(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 albedo, float spec_str, float shininess) {
    float ndl = max(dot(N, L), 0.0);
    if (ndl <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float spec = pow(max(dot(N, H), 0.0), max(shininess, 1.0)) * spec_str;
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

void main() {
    vec3 N = normalize(v_world_normal);
    if (!gl_FrontFacing) N = -N;

    if (kLightingMode == 0u) {
        // Unlit：无光照法线/半球着色（编译期特化后下方全部分支被驱动消除）
        float hemi = clamp(N.y * 0.5 + 0.5, 0.0, 1.0);
        float key  = clamp(dot(N, normalize(vec3(0.45, 0.75, 0.50))) * 0.5 + 0.5, 0.0, 1.0);
        vec3 base  = mix(vec3(0.18, 0.28, 0.34), vec3(0.76, 0.88, 0.82), 0.35 * hemi + 0.65 * key);
        base += 1e-6 * (v_uv.x + v_world_tangent.w);
        out_color = vec4(base, 1.0);
        return;
    }

    vec3 V        = normalize(ubo.camera_pos_count.xyz - v_world_pos);
    vec3 albedo   = ubo.material_base_color.rgb;
    float metallic  = clamp(ubo.material_pbr.x, 0.0, 1.0);
    float roughness = clamp(ubo.material_pbr.y, 0.04, 1.0);
    float spec_str  = ubo.material_pbr.z;
    float shininess = ubo.material_pbr.w;
    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    vec3 Lo = ubo.ambient_color_pad.rgb * albedo;

    // 1. 方向光
    if (ubo.dir_direction_intensity.w > 0.0) {
        vec3 L = normalize(ubo.dir_direction_intensity.xyz);
        vec3 rad = ubo.dir_color_pad.rgb * ubo.dir_direction_intensity.w;
        if (kLightingMode == 1u) {
            Lo += eval_blinn_light(N, V, L, rad, albedo, spec_str, shininess);
        } else {
            Lo += eval_pbr_light(N, V, L, rad, albedo, metallic, roughness, F0);
        }
    }

    // 2. 局部光源（点光源 + 聚光灯，最多 16 盏）
    uint light_count = min(uint(max(ubo.camera_pos_count.w, 0.0) + 0.5), 16u);
    for (uint i = 0u; i < light_count; ++i) {
        vec3 to_light = ubo.local_pos_range[i].xyz - v_world_pos;
        float dist = length(to_light);
        float range = ubo.local_pos_range[i].w;
        if (dist >= range) continue;
        vec3 L = to_light / max(dist, 1e-4);
        float atten = dist_attenuation(dist, range)
                    * spot_attenuation(-to_light, ubo.local_dir_inner[i].xyz, ubo.local_dir_inner[i].w, ubo.local_outer_pad[i].x);
        vec3 rad = ubo.local_color_intensity[i].rgb * (ubo.local_color_intensity[i].a * atten);
        if (kLightingMode == 1u) {
            Lo += eval_blinn_light(N, V, L, rad, albedo, spec_str, shininess);
        } else {
            Lo += eval_pbr_light(N, V, L, rad, albedo, metallic, roughness, F0);
        }
    }

    vec3 final_rgb = (kLightingMode == 2u) ? aces_tonemap(Lo) : clamp(Lo, 0.0, 1.0);
    final_rgb += 1e-6 * (v_uv.x + v_world_tangent.w);
    out_color = vec4(final_rgb, 1.0);
}
