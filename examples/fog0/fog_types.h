#pragma once

#include <ave0/ave0.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>

namespace fog0 {

    [[nodiscard]] inline std::string resolve_asset_root(std::string_view preferred) {
        namespace fs = std::filesystem;
        const std::array<std::string, 5> candidates {
            std::string(preferred),
            "assets/fog",
            "../assets/fog",
            "../../assets/fog",
            "../../../../assets/fog"
        };
        for (const auto& c : candidates) {
            if (!c.empty() && fs::exists(fs::path(c) / "shaders" / "fog-vert.spv")) {
                return c;
            }
        }
        return std::string(preferred);
    }

    inline constexpr ave0::u32 max_local_lights        = 8;
    inline constexpr ave0::u32 max_local_fog_volumes   = 16;
    inline constexpr ave0::u32 max_fog_control_points  = 32;
    inline constexpr ave0::u32 fog_control_grid_size   = 64;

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
        ave0::vec4 params { 1.0f, 0.35f, 32.0f, 0.0f }; // solid, specular, shininess, voxel
        ave0::vec4 base_color { 0.8f, 0.8f, 0.8f, 0.0f }; // rgb, emission
        ave0::vec4 material_params { 0.0f };
    };
    static_assert(sizeof(ModelPushConstants) == 112);

    int run_radiance_check(std::string_view asset_root, bool enable_validation);
    int run_render_check(std::string_view asset_root, std::string_view out_png, ave0::u32 width, ave0::u32 height, bool enable_validation);
    int run_interactive(std::string_view asset_root, ave0::u32 width, ave0::u32 height, bool enable_validation);

} // namespace fog0
