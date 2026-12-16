#pragma once

#include <ave0/error.h>
#include <ave0/reflect/vertex.h>
#include <ave0/render/device.h>

#include <alib0/io.h>

#include <vulkan/vulkan.h>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ave0 {

    /// Vulkan VkShaderModule RAII 封装
    class ShaderModule {
    public:
        ShaderModule() noexcept = default;
        ~ShaderModule() { destroy(); }

        ShaderModule(const ShaderModule&) = delete;
        ShaderModule& operator=(const ShaderModule&) = delete;

        ShaderModule(ShaderModule&& other) noexcept;
        ShaderModule& operator=(ShaderModule&& other) noexcept;

        bool create_from_spirv(
            const Device& device,
            std::span<const u32> spirv_words,
            Reporter rep = Reporter::silent()
        );
        bool load(
            const Device& device,
            alib0::IOContext& io,
            Reporter rep = Reporter::silent()
        );
        inline bool load(
            const Device& device,
            alib0::IOContext&& io,
            Reporter rep = Reporter::silent()
        ) {
            return load(device, io, rep);
        }
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkShaderModule handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        VkShaderModule m_handle { VK_NULL_HANDLE };
    };

    /// Vulkan VkPipelineLayout RAII 封装
    class PipelineLayout {
    public:
        PipelineLayout() noexcept = default;
        ~PipelineLayout() { destroy(); }

        PipelineLayout(const PipelineLayout&) = delete;
        PipelineLayout& operator=(const PipelineLayout&) = delete;

        PipelineLayout(PipelineLayout&& other) noexcept;
        PipelineLayout& operator=(PipelineLayout&& other) noexcept;

        bool create(
            const Device& device,
            std::span<const VkDescriptorSetLayout> set_layouts = {},
            std::span<const VkPushConstantRange> push_constants = {},
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkPipelineLayout handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        VkPipelineLayout m_handle { VK_NULL_HANDLE };
    };

    /// 统一图形管线描述符（同时兼容 Dynamic Rendering 与 Legacy VkRenderPass，彻底消除重载爆炸）
    struct GraphicsPipelineDesc {
        VkPipelineLayout layout { VK_NULL_HANDLE };
        VkShaderModule vertex_shader { VK_NULL_HANDLE };
        VkShaderModule fragment_shader { VK_NULL_HANDLE };
        std::string vertex_entry { "main" };
        std::string fragment_entry { "main" };
        const VkSpecializationInfo* vertex_specialization { nullptr };
        const VkSpecializationInfo* fragment_specialization { nullptr };

        VertexInputState vertex_input {};
        VkPrimitiveTopology topology { VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
        VkPolygonMode polygon_mode { VK_POLYGON_MODE_FILL };
        VkCullModeFlags cull_mode { VK_CULL_MODE_BACK_BIT };
        VkFrontFace front_face { VK_FRONT_FACE_COUNTER_CLOCKWISE };

        bool depth_test { true };
        bool depth_write { true };
        VkCompareOp depth_compare { VK_COMPARE_OP_LESS };
        bool depth_bias_enable { false };
        f32 depth_bias_constant { 0.0f };
        f32 depth_bias_slope { 0.0f };
        bool depth_only { false };

        bool blend_enable { false };
        std::vector<VkPipelineColorBlendAttachmentState> blend_attachments {};
        VkSampleCountFlagBits samples { VK_SAMPLE_COUNT_1_BIT };

        // Legacy 模式：传非空 render_pass；Dynamic Rendering 模式：render_pass 为空并设置格式
        VkRenderPass render_pass { VK_NULL_HANDLE };
        u32 subpass { 0 };
        std::vector<VkFormat> color_formats {};
        VkFormat depth_format { VK_FORMAT_UNDEFINED };
    };

    /// Vulkan 图形管线 RAII 封装
    class GraphicsPipeline {
    public:
        GraphicsPipeline() noexcept = default;
        ~GraphicsPipeline() { destroy(); }

        GraphicsPipeline(const GraphicsPipeline&) = delete;
        GraphicsPipeline& operator=(const GraphicsPipeline&) = delete;

        GraphicsPipeline(GraphicsPipeline&& other) noexcept;
        GraphicsPipeline& operator=(GraphicsPipeline&& other) noexcept;

        bool create(
            const Device& device,
            const GraphicsPipelineDesc& desc,
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkPipeline handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        VkPipeline m_handle { VK_NULL_HANDLE };
    };

    struct ComputePipelineDesc {
        VkPipelineLayout layout { VK_NULL_HANDLE };
        VkShaderModule compute_shader { VK_NULL_HANDLE };
        std::string entry { "main" };
    };

    /// Vulkan 计算管线 RAII 封装
    class ComputePipeline {
    public:
        ComputePipeline() noexcept = default;
        ~ComputePipeline() { destroy(); }

        ComputePipeline(const ComputePipeline&) = delete;
        ComputePipeline& operator=(const ComputePipeline&) = delete;

        ComputePipeline(ComputePipeline&& other) noexcept;
        ComputePipeline& operator=(ComputePipeline&& other) noexcept;

        bool create(
            const Device& device,
            const ComputePipelineDesc& desc,
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkPipeline handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        VkPipeline m_handle { VK_NULL_HANDLE };
    };

} // namespace ave0
