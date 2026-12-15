#pragma once

#include "fog_types.h"

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace fog0 {

    struct FogGpuTimings {
        ave0::f64 shadows_ms { 0.0 };
        ave0::f64 froxel_ms  { 0.0 };
        ave0::f64 main_ms    { 0.0 };
        ave0::f64 total_ms   { 0.0 };
    };

    /// 完整复刻 UnlimitedLife Fog 的核心渲染引擎（同时驱动交互窗口与离屏验收）
    class FogEngine {
    public:
        static constexpr ave0::u32 kFroxelX = 160;
        static constexpr ave0::u32 kFroxelY = 90;
        static constexpr ave0::u32 kFroxelZ = 64;

        bool init(
            ave0::RenderProfile& profile,
            std::string_view assets_dir,
            VkFormat color_format,
            VkFormat depth_format,
            VkRenderPass legacy_render_pass,
            ave0::Reporter rep = ave0::Reporter::silent()
        );

        void destroy() noexcept;

        /// 按当前相机、时间与参数录制完整一帧（阴影 -> 局部雾控制场 -> 4段Froxel -> 岛屿/龙/天空/水面 -> 可选ImGui）
        void record_frame(
            VkCommandBuffer cmd,
            VkImage color_image,
            VkImageView color_view,
            VkImage depth_image,
            VkImageView depth_view,
            VkFramebuffer legacy_fb,
            VkExtent2D extent,
            const ave0::vec3& cam_pos,
            const ave0::mat4& view,
            const ave0::mat4& proj,
            ave0::f32 time_sec,
            ave0::f32 dt,
            bool manual_srgb_encode,
            bool transition_to_present,
            const std::function<void(VkCommandBuffer)>& overlay_fn = {}
        );

        void apply_preset(int index);
        void reset_temporal_history() noexcept { m_history_valid = false; m_frame_counter = 0; }
        void read_gpu_timings(FogGpuTimings& out) const;

        FogSettings settings {};
        FogSettings baseline_settings {};
        LoadedScene scene {};
        std::vector<LocalLight> baseline_lights {};
        std::vector<LocalFogVolume> baseline_volumes {};

        [[nodiscard]] inline bool has_dragon() const noexcept { return m_dragon_index_count > 0; }
        [[nodiscard]] inline ave0::u32 opaque_count() const noexcept { return static_cast<ave0::u32>(scene.opaque_instances.size()); }
        [[nodiscard]] inline ave0::u32 water_count() const noexcept { return static_cast<ave0::u32>(scene.water_instances.size()); }

    private:
        ave0::RenderProfile* m_profile { nullptr };
        const ave0::Device* m_device { nullptr };
        bool m_use_dyn { true };
        VkRenderPass m_legacy_rp { VK_NULL_HANDLE };

        // Geometry
        ave0::Buffer m_cube_vb {}, m_cube_ib {};
        ave0::Buffer m_dragon_vb {}, m_dragon_ib {};
        ave0::u32 m_dragon_index_count { 0 };
        ave0::Buffer m_opaque_ssbo {}, m_water_ssbo {};

        // Textures & Samplers
        ave0::Image m_white_tex {};
        ave0::Image m_water_normal {};
        std::array<ave0::Image, 7> m_block_normals {}; // grass_top, grass_side, stone, wood, leaves, sand, roof
        ave0::Image m_atlas_3d {};
        ave0::Sampler m_linear_sampler {};
        ave0::Sampler m_repeat_sampler {};
        ave0::Sampler m_shadow_sampler {};

        // Shadow maps (2048 Sun + 5x6 512 Point Light Cube Array)
        VkFormat m_shadow_format { VK_FORMAT_D32_SFLOAT };
        ave0::Image m_sun_shadow_img {};
        ave0::Image m_point_shadow_img {};
        std::vector<ave0::ImageView> m_point_layer_views {};
        ave0::RenderPass m_shadow_rp {};
        ave0::Framebuffer m_sun_shadow_fb {};
        std::vector<ave0::Framebuffer> m_point_shadow_fbs {};

        // Uniform & Froxel / Control SSBOs
        ave0::Buffer m_ubo {};
        ave0::Buffer m_local_fog_ssbo {};
        ave0::Buffer m_control_fields_ssbo {};
        ave0::Buffer m_control_density_ssbo {};
        ave0::Buffer m_light_mask_ssbo {};
        ave0::Buffer m_froxel_inj_ssbo {};
        std::array<ave0::Buffer, 2> m_froxel_hist_ssbo {};
        ave0::Buffer m_froxel_int_ssbo {};

        // Shaders, Layouts, Pipelines
        ave0::ShaderModule m_sm_ctrl {}, m_sm_cull {}, m_sm_froxel {}, m_sm_temp {}, m_sm_integ {};
        ave0::ShaderModule m_sm_sh_v {}, m_sm_sh_iv {}, m_sm_sh_f {};
        ave0::ShaderModule m_sm_fog_v {}, m_sm_fog_iv {}, m_sm_fog_f {};
        ave0::ShaderModule m_sm_sky_v {}, m_sm_sky_f {};

        ave0::DescriptorSetLayout m_dsl_ctrl {}, m_dsl_cull {}, m_dsl_froxel {}, m_dsl_temp {}, m_dsl_integ {};
        ave0::DescriptorSetLayout m_dsl_shadow {}, m_dsl_fog {}, m_dsl_sky {};

        ave0::PipelineLayout m_pl_ctrl {}, m_pl_cull {}, m_pl_froxel {}, m_pl_temp {}, m_pl_integ {};
        ave0::PipelineLayout m_pl_shadow {}, m_pl_fog {}, m_pl_sky {};

        ave0::ComputePipeline m_cp_ctrl {}, m_cp_cull {}, m_cp_froxel {}, m_cp_temp {}, m_cp_integ {};
        ave0::GraphicsPipeline m_gp_sh {}, m_gp_sh_inst {};
        ave0::GraphicsPipeline m_gp_fog {}, m_gp_fog_inst {}, m_gp_water {}, m_gp_sky {};

        // Descriptor sets
        VkDescriptorSet m_ds_ctrl { VK_NULL_HANDLE };
        VkDescriptorSet m_ds_cull { VK_NULL_HANDLE };
        VkDescriptorSet m_ds_froxel { VK_NULL_HANDLE };
        std::array<VkDescriptorSet, 2> m_ds_temp {};
        std::array<VkDescriptorSet, 2> m_ds_integ {};
        VkDescriptorSet m_ds_shadow { VK_NULL_HANDLE };
        VkDescriptorSet m_ds_fog_opaque { VK_NULL_HANDLE };
        VkDescriptorSet m_ds_fog_water { VK_NULL_HANDLE };
        VkDescriptorSet m_ds_sky { VK_NULL_HANDLE };

        ave0::QueryPool m_query_pool {};

        // Temporal / shadow state
        ave0::mat4 m_prev_view { 1.0f };
        ave0::mat4 m_prev_view_proj { 1.0f };
        bool m_history_valid { false };
        ave0::u32 m_hist_idx { 0 };
        ave0::u32 m_frame_counter { 0 };
        bool m_point_shadows_initialized { false };
        bool m_queries_submitted { false };
        ave0::f32 m_fog_phase { 0.0f };
    };

} // namespace fog0
