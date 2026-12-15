#pragma once

#include <ave0/ave0.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fog0 {

    inline constexpr ave0::u32 max_local_lights        = 8;
    inline constexpr ave0::u32 max_shadow_lights       = 5;
    inline constexpr ave0::u32 point_shadow_faces      = 6;
    inline constexpr ave0::u32 point_shadow_resolution = 512;
    inline constexpr ave0::u32 sun_shadow_resolution   = 2048;
    inline constexpr ave0::u32 max_local_fog_volumes   = 16;
    inline constexpr ave0::u32 max_fog_control_points  = 32;
    inline constexpr ave0::u32 fog_control_grid_size   = 64;
    inline constexpr int       scene_preset_count      = 8;

    [[nodiscard]] inline std::string resolve_assets_dir(std::string_view preferred = "assets") {
        namespace fs = std::filesystem;
        const std::array<std::string, 5> candidates {
            std::string(preferred),
            "assets",
            "../assets",
            "../../assets",
            "../../../../assets"
        };
        for (const auto& c : candidates) {
            if (!c.empty() && fs::exists(fs::path(c) / "fog" / "shaders" / "fog-vert.spv")) {
                return c;
            }
        }
        return std::string(preferred);
    }

    struct alignas(16) CameraFogUbo {
        ave0::mat4 view { 0.0f };
        ave0::mat4 proj { 0.0f };
        ave0::vec4 fog_color { 0.0f };
        ave0::vec4 fog_params { 0.0f };
        ave0::vec4 camera_position { 0.0f };
        ave0::vec4 light_direction { 0.0f };
        ave0::vec4 light_color { 0.0f };
        ave0::vec4 fog_extra { 0.0f };
        ave0::vec4 fog_anim { 0.0f };
        ave0::mat4 inverse_view_proj { 0.0f };
        ave0::vec4 froxel_grid { 0.0f };
        ave0::mat4 light_view_proj[2] { ave0::mat4(0.0f), ave0::mat4(0.0f) };
        ave0::mat4 previous_view { 0.0f };
        ave0::mat4 previous_view_proj { 0.0f };
        ave0::vec4 shadow_params { 0.0f };
        ave0::vec4 local_light_info { 0.0f };
        ave0::vec4 local_light_position_range[max_local_lights] {};
        ave0::vec4 local_light_color_intensity[max_local_lights] {};
        ave0::vec4 local_light_params[max_local_lights] {};
        ave0::vec4 volume_params { 0.0f };
        ave0::vec4 fog_shape { 0.0f };
        ave0::vec4 temporal { 0.0f };
        ave0::vec4 local_fog_info { 0.0f };
        ave0::vec4 display_params { 0.0f };
        ave0::vec4 surface_params { 0.0f };
    };
    static_assert(offsetof(CameraFogUbo, inverse_view_proj) == 240);
    static_assert(offsetof(CameraFogUbo, froxel_grid) == 304);
    static_assert(offsetof(CameraFogUbo, light_view_proj) == 320);
    static_assert(offsetof(CameraFogUbo, local_light_info) == 592);
    static_assert(offsetof(CameraFogUbo, temporal) == 1024);
    static_assert(offsetof(CameraFogUbo, display_params) == 1056);
    static_assert(sizeof(CameraFogUbo) == 1088);

    struct alignas(16) GpuFogVolume {
        ave0::mat4 world_to_local { 1.0f };
        ave0::vec4 scattering { 0.0f };
        ave0::vec4 params { 0.0f };
        ave0::vec4 tex_tiling { 0.0f };
        ave0::vec4 tex_offset { 0.0f };
        ave0::vec4 atlas_offset { 0.0f };
        ave0::vec4 atlas_scale { 0.0f };
        ave0::vec4 bounds { 0.0f };
    };
    static_assert(sizeof(GpuFogVolume) == 176);

    struct alignas(16) LocalFogUpload {
        ave0::uvec4 counts { 0u };
        std::array<GpuFogVolume, max_local_fog_volumes> entries {};
    };
    static_assert(offsetof(LocalFogUpload, entries) == 16);
    static_assert(sizeof(LocalFogUpload) == 2832);

    struct alignas(16) GpuFogControlPoint {
        ave0::vec4 position_radius { 0.0f };
        ave0::vec4 density_softness { 0.0f };
    };
    static_assert(sizeof(GpuFogControlPoint) == 32);

    struct alignas(16) GpuFogControlField {
        ave0::uvec4 info { 0u };
        ave0::vec4 noise { 0.0f };
        ave0::vec4 noise_offset { 0.0f };
        std::array<GpuFogControlPoint, max_fog_control_points> points {};
    };
    static_assert(offsetof(GpuFogControlField, points) == 48);
    static_assert(sizeof(GpuFogControlField) == 1072);

    struct alignas(16) ModelPushConstants {
        ave0::mat4 model { 1.0f };
        ave0::vec4 params { 1.0f, 0.08f, 24.0f, 0.0f };          // solid, specular, shininess, voxel
        ave0::vec4 base_color { 1.0f, 1.0f, 1.0f, 0.0f };        // rgb, emission
        ave0::vec4 material_params { 0.0f, 0.0f, 0.0f, 0.0f };   // normal_layer, 0, 0, 0
    };
    static_assert(sizeof(ModelPushConstants) == 112);

    struct alignas(16) ShadowPushConstants {
        ave0::mat4 model { 1.0f };
        ave0::mat4 light_view_proj { 1.0f };
    };
    static_assert(sizeof(ShadowPushConstants) == 128);

    struct LocalLight {
        std::string tag {};
        ave0::vec3 position { 0.0f };
        ave0::vec3 color { 1.0f, 0.48f, 0.16f };
        ave0::f32 intensity { 30.0f };
        ave0::f32 range { 12.0f };
        ave0::f32 radius { 0.08f };
        bool enabled { true };
        bool cast_shadow { true };
    };

    struct FogControlPoint {
        ave0::vec3 position { 0.5f };
        ave0::f32 radius { 0.25f };
        ave0::f32 density { 1.0f };
        ave0::f32 softness { 0.75f };
        ave0::vec3 amplitude { 0.05f };
        ave0::f32 phase { 0.0f };
        int frequency { 1 };
    };

    struct FogControlField {
        bool enabled { false };
        bool animated { false };
        ave0::f32 period { 12.0f };
        ave0::f32 noise_scale { 6.0f };
        ave0::f32 noise_strength { 0.65f };
        int octaves { 3 };
        int seed { 1 };
        std::vector<FogControlPoint> points {};
        ave0::f64 cycle { 0.0 };
    };

    struct LocalFogVolume {
        std::string tag {};
        ave0::vec3 pos { 0.0f };
        ave0::vec3 scale { 1.0f };
        ave0::vec3 axis { 0.0f, 1.0f, 0.0f };
        ave0::f32 angle { 0.0f };
        int shape { 0 };
        ave0::f32 density { 0.15f };
        ave0::vec3 color { 0.75f, 0.82f, 0.90f };
        ave0::f32 albedo { 0.90f };
        ave0::f32 edge_fade { 0.20f };
        bool enabled { true };
        FogControlField control {};
    };

    struct DirectDrawItem {
        std::string tag {};
        ModelPushConstants draw_data {};
        bool is_dragon { false };
        bool cast_shadow { true };
    };

    /// 完整场景加载结果（直接解析自 assets/scene.json）
    struct LoadedScene {
        std::vector<ModelPushConstants> opaque_instances {};
        std::vector<ModelPushConstants> water_instances {};
        std::vector<DirectDrawItem> direct_draws {};
        std::vector<LocalLight> lights {};
        std::vector<LocalFogVolume> fog_volumes {};
        ave0::u32 total_entities { 0 };
    };

    /// 完整运行期参数（覆盖原版 Fog 的全局雾/Froxel/阴影/太阳/天气/8 套预设）
    struct FogSettings {
        // 全局雾
        ave0::vec3 fog_color { 0.55f, 0.68f, 0.78f };
        ave0::f32 fog_start { 8.0f };
        ave0::f32 density { 0.05f };
        ave0::f32 mist_density { 0.02f };
        ave0::f32 height_falloff { 0.35f };
        ave0::f32 ground_y { -0.5f };
        ave0::f32 noise_scale { 0.09f };
        ave0::f32 noise_amount { 0.50f };
        ave0::f32 anim_period { 60.0f };
        ave0::f32 anim_amplitude { 0.35f };
        ave0::f32 anim_frequency { 0.06f };

        // 太阳与环境光
        ave0::vec3 sun_direction { -0.45f, 0.85f, 0.55f };
        ave0::vec3 sun_color { 1.0f, 0.94f, 0.82f };
        ave0::f32 ambient { 0.24f };
        bool specular { true };
        ave0::f32 sky_exposure { 1.0f };

        // Froxel 体积与阴影
        bool temporal { true };
        ave0::f32 history_weight { 0.90f };
        ave0::f32 anisotropy { 0.45f };
        ave0::f32 scattering_albedo { 0.90f };
        int light_steps { 4 };
        ave0::f32 sunlight_path { 40.0f };
        int weather { 0 };
        ave0::f32 layer_center { 18.0f };
        ave0::f32 layer_thickness { 5.0f };
        ave0::f32 wind_speed { 0.35f };
        bool shadows { true };
        ave0::f32 shadow_bias { 0.001f };
        ave0::f32 normal_bias { 0.035f };
        ave0::f32 sun_extent { 48.0f };
        int surface_shadow_radius { 2 };
        int debug { 0 };
        ave0::f32 exposure_ev { 0.0f };
        bool tone_mapping { true };
        bool near_cutoff { false };
        ave0::f32 surface_wind { 1.0f };
        ave0::f32 water_normal { 1.0f };
        bool local_lights_enabled { true };
        bool point_shadows_enabled { true };
        int active_preset { 0 };
    };

    bool load_scene_json(std::string_view scene_path, LoadedScene& out, ave0::Reporter rep = ave0::Reporter::silent());
    void load_config_fog_json(std::string_view config_path, FogSettings& settings);
    void apply_scene_preset(
        int preset_index,
        const FogSettings& baseline_settings,
        const std::vector<LocalLight>& baseline_lights,
        const std::vector<LocalFogVolume>& baseline_volumes,
        FogSettings& settings,
        std::vector<LocalLight>& lights,
        std::vector<LocalFogVolume>& volumes
    );
    [[nodiscard]] const char* preset_name(int index) noexcept;

    int run_radiance_check(std::string_view assets_dir, bool enable_validation);
    int run_render_check(std::string_view assets_dir, std::string_view out_png, ave0::u32 width, ave0::u32 height, bool enable_validation);
    int run_interactive(std::string_view assets_dir, ave0::u32 width, ave0::u32 height, bool enable_validation);

} // namespace fog0
