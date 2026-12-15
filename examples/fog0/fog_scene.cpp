#include "fog_types.h"

#include <alib0/data/json.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>

namespace fog0 {

namespace {

    struct MaterialDesc {
        ave0::vec3 color { 1.0f };
        ave0::f32 specular { 0.08f };
        ave0::f32 shininess { 24.0f };
        ave0::f32 emission { 0.0f };
        int voxel { 0 };
        int normal_layer { 0 };
    };

    [[nodiscard]] int normal_layer_of(std::string_view name) noexcept {
        if (name == "grass")  return 1;
        if (name == "stone")  return 2;
        if (name == "wood")   return 3;
        if (name == "leaves") return 4;
        if (name == "sand")   return 5;
        if (name == "roof")   return 6;
        return 0;
    }

    [[nodiscard]] ave0::f32 read_f32(const alib0::Data::Object* obj, std::string_view key, ave0::f32 def) noexcept {
        if (!obj) return def;
        if (const auto* n = obj->try_at(key); n && n->is_value()) {
            return static_cast<ave0::f32>(n->value().try_to<double>().value_or(def));
        }
        return def;
    }

    [[nodiscard]] int read_int(const alib0::Data::Object* obj, std::string_view key, int def) noexcept {
        if (!obj) return def;
        if (const auto* n = obj->try_at(key); n && n->is_value()) {
            return static_cast<int>(n->value().try_to<ave0::i64>().value_or(def));
        }
        return def;
    }

    [[nodiscard]] bool read_bool(const alib0::Data::Object* obj, std::string_view key, bool def) noexcept {
        if (!obj) return def;
        if (const auto* n = obj->try_at(key); n && n->is_value()) {
            return n->value().try_to<bool>().value_or(def);
        }
        return def;
    }

    [[nodiscard]] std::string read_str(const alib0::Data::Object* obj, std::string_view key, std::string_view def = {}) {
        if (!obj) return std::string(def);
        if (const auto* n = obj->try_at(key); n && n->is_value()) {
            return std::string(n->value().as_string_view());
        }
        return std::string(def);
    }

    [[nodiscard]] ave0::vec3 read_vec3(const alib0::Data::Object* obj, std::string_view key, ave0::vec3 def) noexcept {
        if (!obj) return def;
        const auto* n = obj->try_at(key);
        if (!n) return def;
        const auto* arr = n->try_array();
        if (!arr || arr->size() < 3) return def;
        return ave0::vec3(
            static_cast<ave0::f32>((*arr)[0].value().try_to<double>().value_or(def.x)),
            static_cast<ave0::f32>((*arr)[1].value().try_to<double>().value_or(def.y)),
            static_cast<ave0::f32>((*arr)[2].value().try_to<double>().value_or(def.z))
        );
    }

    [[nodiscard]] ave0::mat4 make_model_matrix(ave0::vec3 pos, ave0::vec3 axis, ave0::f32 angle_deg, ave0::vec3 scale) {
        ave0::mat4 m = glm::translate(ave0::mat4(1.0f), pos);
        if (angle_deg != 0.0f && glm::dot(axis, axis) > 1e-6f) {
            m = glm::rotate(m, glm::radians(angle_deg), glm::normalize(axis));
        }
        return glm::scale(m, scale);
    }

    [[nodiscard]] std::string read_file_text(std::string_view path) {
        std::ifstream ifs(std::string(path), std::ios::binary | std::ios::ate);
        if (!ifs.is_open()) return {};
        const auto sz = static_cast<ave0::usize>(ifs.tellg());
        ifs.seekg(0);
        std::string out(sz, '\0');
        if (sz > 0) ifs.read(out.data(), static_cast<std::streamsize>(sz));
        return out;
    }

    LocalFogVolume make_cloud(std::string tag, ave0::vec3 pos, ave0::vec3 size, ave0::f32 density, ave0::vec3 color, ave0::f32 period, int seed) {
        LocalFogVolume v;
        v.tag = std::move(tag);
        v.pos = pos;
        v.scale = size;
        v.density = density;
        v.color = color;
        v.albedo = 0.96f;
        v.edge_fade = 0.25f;
        v.enabled = true;
        v.control.enabled = true;
        v.control.animated = true;
        v.control.period = period;
        v.control.seed = seed;
        v.control.noise_scale = 4.0f;
        v.control.noise_strength = 0.55f;
        v.control.octaves = 3;
        constexpr std::array<ave0::vec3, 6> pts {
            ave0::vec3(0.25f, 0.40f, 0.30f), ave0::vec3(0.50f, 0.55f, 0.35f),
            ave0::vec3(0.75f, 0.42f, 0.40f), ave0::vec3(0.30f, 0.60f, 0.65f),
            ave0::vec3(0.55f, 0.40f, 0.70f), ave0::vec3(0.75f, 0.58f, 0.70f)
        };
        for (ave0::u32 i = 0; i < pts.size(); ++i) {
            v.control.points.push_back(FogControlPoint {
                .position  = pts[i],
                .radius    = 0.34f,
                .density   = 1.6f,
                .softness  = 0.85f,
                .amplitude = ave0::vec3(0.08f, 0.10f, 0.07f),
                .phase     = static_cast<ave0::f32>(i),
                .frequency = 1 + static_cast<int>(i % 2)
            });
        }
        return v;
    }

    LocalFogVolume make_bank(std::string tag, ave0::vec3 pos, ave0::vec3 size, ave0::f32 density, ave0::vec3 color, ave0::f32 period, int seed, ave0::f32 nscale, ave0::f32 nstr, ave0::f32 amp) {
        auto v = make_cloud(std::move(tag), pos, size, density, color, period, seed);
        v.edge_fade = 0.38f;
        v.albedo = 0.98f;
        v.control.noise_scale = nscale;
        v.control.noise_strength = nstr;
        for (auto& pt : v.control.points) {
            pt.radius = 0.40f;
            pt.amplitude = ave0::vec3(amp);
        }
        return v;
    }

} // namespace

bool load_scene_json(std::string_view scene_path, LoadedScene& out, ave0::Reporter rep) {
    out = {};
    const std::string text = read_file_text(scene_path);
    if (text.empty()) {
        rep.report(ave0::ErrorAve::ShapeLoadFailed, "Cannot read scene file '{}'", scene_path);
        return false;
    }

    alib0::Data root;
    alib0::data::JSON parser;
    if (!parser.parse(text, root, rep) || !root.is_object()) {
        rep.report(ave0::ErrorAve::ShapeLoadFailed, "Failed to parse JSON in '{}'", scene_path);
        return false;
    }

    const auto* root_obj = root.try_object();
    std::unordered_map<std::string, MaterialDesc> materials;
    if (const auto* mats = root_obj->try_at("materials"); mats && mats->is_object()) {
        for (const auto& [name, node] : *mats->try_object()) {
            const auto* mo = node.try_object();
            materials.emplace(std::string(name), MaterialDesc {
                .color        = read_vec3(mo, "color", ave0::vec3(1.0f)),
                .specular     = read_f32(mo, "specular", 0.08f),
                .shininess    = read_f32(mo, "shininess", 24.0f),
                .emission     = read_f32(mo, "emission", 0.0f),
                .voxel        = read_int(mo, "voxel", 0),
                .normal_layer = normal_layer_of(name)
            });
        }
    }

    const auto make_pc = [](const ave0::mat4& model, bool solid, const MaterialDesc& m) {
        ModelPushConstants pc {};
        pc.model           = model;
        pc.params          = ave0::vec4(solid ? 1.0f : 0.0f, m.specular, m.shininess, static_cast<ave0::f32>(m.voxel));
        pc.base_color      = ave0::vec4(m.color, m.emission);
        pc.material_params = ave0::vec4(static_cast<ave0::f32>(m.normal_layer), 0.0f, 0.0f, 0.0f);
        return pc;
    };

    if (const auto* cubes = root_obj->try_at("cubes"); cubes && cubes->is_array()) {
        for (const auto& entry : *cubes->try_array()) {
            const auto* co = entry.try_object();
            if (!co) continue;
            const std::string mat_name = read_str(co, "material");
            const auto it = materials.find(mat_name);
            const MaterialDesc mat = (it != materials.end()) ? it->second : MaterialDesc {};
            const bool solid       = read_bool(co, "solid", true);
            const bool cast_shadow = read_bool(co, "shadow", true);
            const ave0::mat4 model = make_model_matrix(
                read_vec3(co, "pos", ave0::vec3(0.0f)),
                read_vec3(co, "axis", ave0::vec3(0.0f, 1.0f, 0.0f)),
                read_f32(co, "angle", 0.0f),
                read_vec3(co, "scale", ave0::vec3(1.0f))
            );
            const auto pc = make_pc(model, solid, mat);
            const bool batch = (mat.emission <= 0.0f && cast_shadow);
            if (batch) {
                if (mat.voxel == 5) out.water_instances.push_back(pc);
                else                out.opaque_instances.push_back(pc);
            } else {
                out.direct_draws.push_back(DirectDrawItem {
                    .tag         = read_str(co, "tag", "cube"),
                    .draw_data   = pc,
                    .is_dragon   = false,
                    .cast_shadow = cast_shadow
                });
            }
            ++out.total_entities;
        }
    }

    if (const auto* dragon = root_obj->try_at("dragon"); dragon && dragon->is_object()) {
        const auto* d = dragon->try_object();
        const std::string mat_name = read_str(d, "material", "jade");
        const auto it = materials.find(mat_name);
        const MaterialDesc mat = (it != materials.end()) ? it->second : MaterialDesc {};
        const ave0::mat4 model = make_model_matrix(
            read_vec3(d, "pos", ave0::vec3(0.0f)),
            read_vec3(d, "axis", ave0::vec3(0.0f, 1.0f, 0.0f)),
            read_f32(d, "angle", 0.0f),
            read_vec3(d, "scale", ave0::vec3(1.0f))
        );
        out.direct_draws.push_back(DirectDrawItem {
            .tag         = read_str(d, "tag", "dragon"),
            .draw_data   = make_pc(model, read_bool(d, "solid", true), mat),
            .is_dragon   = true,
            .cast_shadow = read_bool(d, "shadow", true)
        });
        ++out.total_entities;
    }

    if (const auto* lights = root_obj->try_at("lights"); lights && lights->is_array()) {
        for (const auto& entry : *lights->try_array()) {
            if (out.lights.size() >= max_local_lights) break;
            const auto* lo = entry.try_object();
            if (!lo) continue;
            out.lights.push_back(LocalLight {
                .tag         = read_str(lo, "tag", "light"),
                .position    = read_vec3(lo, "pos", ave0::vec3(0.0f)),
                .color       = read_vec3(lo, "color", ave0::vec3(1.0f, 0.48f, 0.16f)),
                .intensity   = read_f32(lo, "intensity", 30.0f),
                .range       = read_f32(lo, "range", 12.0f),
                .radius      = read_f32(lo, "radius", 0.08f),
                .enabled     = read_bool(lo, "enabled", true),
                .cast_shadow = read_bool(lo, "shadow", true)
            });
        }
    }

    if (const auto* fvs = root_obj->try_at("fog_volumes"); fvs && fvs->is_array()) {
        for (const auto& entry : *fvs->try_array()) {
            if (out.fog_volumes.size() >= max_local_fog_volumes) break;
            const auto* fo = entry.try_object();
            if (!fo) continue;
            LocalFogVolume v;
            v.tag       = read_str(fo, "tag", "fog");
            v.pos       = read_vec3(fo, "pos", ave0::vec3(0.0f));
            v.scale     = read_vec3(fo, "scale", ave0::vec3(4.0f));
            v.axis      = read_vec3(fo, "axis", ave0::vec3(0.0f, 1.0f, 0.0f));
            v.angle     = read_f32(fo, "angle", 0.0f);
            v.shape     = read_int(fo, "shape", 0);
            v.density   = read_f32(fo, "density", 0.15f);
            v.color     = read_vec3(fo, "color", ave0::vec3(0.75f, 0.82f, 0.90f));
            v.albedo    = read_f32(fo, "albedo", 0.90f);
            v.edge_fade = read_f32(fo, "edge_fade", 0.20f);
            v.enabled   = read_bool(fo, "enabled", true);
            if (const auto* cf = fo->try_at("control_field"); cf && cf->is_object()) {
                const auto* cfo = cf->try_object();
                v.control.enabled        = read_bool(cfo, "enabled", false);
                v.control.animated       = read_bool(cfo, "animated", false);
                v.control.period         = read_f32(cfo, "period", 12.0f);
                v.control.noise_scale    = read_f32(cfo, "noise_scale", 6.0f);
                v.control.noise_strength = read_f32(cfo, "noise_strength", 0.65f);
                v.control.octaves        = read_int(cfo, "octaves", 3);
                v.control.seed           = read_int(cfo, "seed", 1);
                if (const auto* pts = cfo->try_at("points"); pts && pts->is_array()) {
                    for (const auto& p : *pts->try_array()) {
                        const auto* po = p.try_object();
                        if (!po) continue;
                        v.control.points.push_back(FogControlPoint {
                            .position  = read_vec3(po, "position", ave0::vec3(0.5f)),
                            .radius    = read_f32(po, "radius", 0.25f),
                            .density   = read_f32(po, "density", 1.0f),
                            .softness  = read_f32(po, "softness", 0.75f),
                            .amplitude = read_vec3(po, "amplitude", ave0::vec3(0.05f)),
                            .phase     = read_f32(po, "phase", 0.0f),
                            .frequency = read_int(po, "frequency", 1)
                        });
                    }
                }
            }
            out.fog_volumes.push_back(std::move(v));
        }
    }
    return true;
}

void load_config_fog_json(std::string_view config_path, FogSettings& s) {
    const std::string text = read_file_text(config_path);
    if (text.empty()) return;
    alib0::Data root;
    alib0::data::JSON parser;
    if (!parser.parse(text, root) || !root.is_object()) return;
    const auto* ro = root.try_object();
    if (const auto* fog = ro->try_at("fog"); fog && fog->is_object()) {
        const auto* fo = fog->try_object();
        s.fog_color      = read_vec3(fo, "color", s.fog_color);
        s.fog_start      = read_f32(fo, "start", s.fog_start);
        s.density        = read_f32(fo, "density", s.density);
        s.mist_density   = read_f32(fo, "mist_density", s.mist_density);
        s.height_falloff = read_f32(fo, "height_falloff", s.height_falloff);
        s.ground_y       = read_f32(fo, "ground_y", s.ground_y);
        s.noise_scale    = read_f32(fo, "noise_scale", s.noise_scale);
        s.noise_amount   = read_f32(fo, "noise_amount", s.noise_amount);
        s.anim_period    = read_f32(fo, "anim_period", s.anim_period);
        s.anim_amplitude = read_f32(fo, "anim_amplitude", s.anim_amplitude);
        s.anim_frequency = read_f32(fo, "anim_frequency", s.anim_frequency);
    }
    if (const auto* lighting = ro->try_at("lighting"); lighting && lighting->is_object()) {
        const auto* lo = lighting->try_object();
        s.ambient  = read_f32(lo, "ambient", s.ambient);
        s.specular = read_bool(lo, "specular", s.specular);
    }
}

const char* preset_name(int index) noexcept {
    constexpr std::array<const char*, scene_preset_count> names {
        "0 · 默认体素岛屿",
        "1 · 晨雾浮云",
        "2 · 低地晨岚",
        "3 · 暖阳丁达尔光束",
        "4 · 晨光云海",
        "5 · 暮色低云",
        "6 · 夜间灯火云雾",
        "7 · 清澈微雾"
    };
    return names[static_cast<ave0::usize>(std::clamp(index, 0, scene_preset_count - 1))];
}

void apply_scene_preset(
    int preset_index,
    const FogSettings& baseline_settings,
    const std::vector<LocalLight>& baseline_lights,
    const std::vector<LocalFogVolume>& baseline_volumes,
    FogSettings& s,
    std::vector<LocalLight>& lights,
    std::vector<LocalFogVolume>& volumes
) {
    preset_index = std::clamp(preset_index, 0, scene_preset_count - 1);
    s = baseline_settings;
    lights = baseline_lights;
    volumes = baseline_volumes;
    s.active_preset = preset_index;
    if (preset_index == 0) return;

    volumes.clear();
    s.weather = 0;
    s.near_cutoff = false;
    s.debug = 0;
    s.tone_mapping = true;
    s.exposure_ev = 0.0f;
    s.scattering_albedo = 0.95f;
    s.density = 0.0015f;
    s.mist_density = 0.002f;
    s.height_falloff = 0.6f;
    s.ground_y = 0.0f;
    s.noise_amount = 0.3f;
    s.anim_amplitude = 0.1f;
    s.fog_color = { 0.93f, 0.95f, 0.98f };
    s.sun_color = { 1.0f, 1.0f, 1.0f };
    s.ambient = 0.38f;
    s.sun_direction = glm::normalize(ave0::vec3(-0.4f, 0.8f, 0.3f));
    for (auto& l : lights) l.enabled = false;

    if (preset_index == 1) {
        s.anisotropy = 0.25f;
        volumes.push_back(make_cloud("preset-white-front", { 3, 3.5f, 4 }, { 10, 6, 9 }, 0.9f, { 0.97f, 0.98f, 1.0f }, 14.0f, 17));
        volumes.push_back(make_cloud("preset-white-island", { -5, 4, -3 }, { 9, 5, 10 }, 0.7f, { 0.97f, 0.98f, 1.0f }, 18.0f, 31));
    } else if (preset_index == 2) {
        s.density = 0.001f;
        s.mist_density = 0.018f;
        s.height_falloff = 1.2f;
        s.sun_color = { 1.0f, 0.91f, 0.79f };
        s.sun_direction = glm::normalize(ave0::vec3(-0.8f, 0.3f, 0.4f));
        s.anisotropy = 0.35f;
        volumes.push_back(make_cloud("preset-ground-east", { 3, 1.8f, 4 }, { 18, 2.4f, 12 }, 0.8f, { 0.9f, 0.95f, 1.0f }, 30.0f, 53));
        volumes.push_back(make_cloud("preset-ground-west", { -7, 2.4f, -5 }, { 14, 2.8f, 13 }, 0.65f, { 0.93f, 0.96f, 1.0f }, 36.0f, 71));
    } else if (preset_index == 3) {
        s.density = 0.008f;
        s.sun_color = { 1.0f, 0.68f, 0.38f };
        s.ambient = 0.18f;
        s.sun_direction = glm::normalize(ave0::vec3(-0.9f, 0.22f, 0.3f));
        s.anisotropy = 0.6f;
        s.shadows = true;
        for (auto& l : lights) { l.enabled = true; l.intensity *= 1.4f; }
        volumes.push_back(make_cloud("preset-warm-beams", { -2, 4, 2 }, { 18, 9, 18 }, 0.32f, { 0.96f, 0.94f, 0.9f }, 24.0f, 97));
    } else if (preset_index == 4) {
        s.density = 0.0008f;
        s.mist_density = 0.0008f;
        s.fog_color = { 0.93f, 0.87f, 0.79f };
        s.sun_color = { 1.0f, 0.78f, 0.55f };
        s.ambient = 0.30f;
        s.sun_direction = glm::normalize(ave0::vec3(-0.62f, 0.38f, 0.36f));
        s.anisotropy = 0.72f;
        s.exposure_ev = 0.12f;
        for (auto& l : lights) { l.enabled = true; l.intensity *= 0.9f; }
        volumes.push_back(make_bank("preset-dawn-bridge", { 8, 2.4f, 0 }, { 13, 3.6f, 8 }, 0.62f, { 0.98f, 0.92f, 0.84f }, 14.0f, 401, 4.5f, 0.92f, 0.30f));
        volumes.push_back(make_bank("preset-dawn-dragon", { -1, 3.2f, 1 }, { 10, 3.2f, 8 }, 0.50f, { 1.0f, 0.94f, 0.86f }, 18.0f, 402, 4.0f, 0.88f, 0.26f));
        volumes.push_back(make_bank("preset-dawn-house", { -6, 2.2f, -4 }, { 9, 3.0f, 7 }, 0.42f, { 0.96f, 0.90f, 0.84f }, 12.0f, 403, 4.6f, 0.90f, 0.30f));
    } else if (preset_index == 5) {
        s.density = 0.003f;
        s.mist_density = 0.014f;
        s.fog_color = { 0.88f, 0.62f, 0.52f };
        s.sun_color = { 1.0f, 0.52f, 0.28f };
        s.ambient = 0.16f;
        s.sun_direction = glm::normalize(ave0::vec3(0.85f, 0.18f, -0.45f));
        s.anisotropy = 0.68f;
        for (auto& l : lights) { l.enabled = true; l.intensity *= 1.5f; }
        volumes.push_back(make_bank("preset-dusk-valley", { 0, 2.5f, 0 }, { 24, 3.5f, 20 }, 0.48f, { 0.95f, 0.72f, 0.58f }, 22.0f, 501, 4.2f, 0.85f, 0.25f));
    } else if (preset_index == 6) {
        s.density = 0.004f;
        s.mist_density = 0.022f;
        s.fog_color = { 0.14f, 0.20f, 0.32f };
        s.sun_color = { 0.25f, 0.36f, 0.58f };
        s.ambient = 0.08f;
        s.sun_direction = glm::normalize(ave0::vec3(-0.35f, 0.65f, -0.55f));
        s.anisotropy = 0.55f;
        s.exposure_ev = 0.35f;
        for (auto& l : lights) { l.enabled = true; l.intensity *= 2.0f; }
        volumes.push_back(make_bank("preset-night-mist", { 0, 2.0f, 0 }, { 26, 4.0f, 24 }, 0.38f, { 0.32f, 0.44f, 0.64f }, 26.0f, 601, 3.8f, 0.80f, 0.22f));
    } else {
        s.density = 0.002f;
        s.mist_density = 0.0f;
        s.sun_color = { 1.0f, 0.96f, 0.88f };
        s.ambient = 0.30f;
        s.sun_direction = glm::normalize(ave0::vec3(-0.45f, 0.85f, 0.55f));
        for (auto& l : lights) l.enabled = true;
    }
}

} // namespace fog0
