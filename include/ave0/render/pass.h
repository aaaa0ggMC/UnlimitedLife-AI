#pragma once

#include <ave0/error.h>
#include <ave0/render/descriptor_pool.h>
#include <ave0/render/device.h>
#include <ave0/render/pipeline.h>

#include <alib0/data.h>
#include <alib0/io/context.h>

#include <vulkan/vulkan.h>

#include <span>
#include <string_view>
#include <vector>

namespace ave0 {

    /// 解析简明 JSON 描述符绑定表，如 `[["ubo",0],["ssbo",12]]` 或 `{"stage":"fragment","bindings":[...]}`
    [[nodiscard]] inline std::vector<DescriptorBinding> parse_descriptor_bindings(
        std::string_view json_spec,
        VkShaderStageFlags default_stage = VK_SHADER_STAGE_FRAGMENT_BIT,
        Reporter rep = Reporter::silent()
    ) {
        const auto parse_stage = [](std::string_view spec, VkShaderStageFlags fallback) noexcept -> VkShaderStageFlags {
            if (spec.empty()) return fallback;
            VkShaderStageFlags flags = 0;
            usize pos = 0;
            while (pos < spec.size()) {
                const usize bar = spec.find('|', pos);
                const std::string_view part = (bar == std::string_view::npos) ? spec.substr(pos) : spec.substr(pos, bar - pos);
                if (part == "vertex") flags |= VK_SHADER_STAGE_VERTEX_BIT;
                else if (part == "fragment") flags |= VK_SHADER_STAGE_FRAGMENT_BIT;
                else if (part == "compute") flags |= VK_SHADER_STAGE_COMPUTE_BIT;
                else if (part == "all") flags |= VK_SHADER_STAGE_ALL;
                if (bar == std::string_view::npos) break;
                pos = bar + 1;
            }
            return flags ? flags : fallback;
        };

        auto io = alib0::IOContext::from_memory_view(json_spec);
        alib0::Data doc;
        if (!doc.load(io, alib0::data::JSON{}, rep)) {
            return {};
        }

        VkShaderStageFlags stage = default_stage;
        const alib0::Data* arr = &doc;
        if (doc.is_object()) {
            const auto& obj = doc.object();
            if (auto it = obj.find("stage"); it != obj.end() && it->second.is_value()) {
                stage = parse_stage(it->second.value().as_string_view(), stage);
            }
            if (auto it = obj.find("bindings"); it != obj.end() && it->second.is_array()) {
                arr = &it->second;
            }
        }

        std::vector<DescriptorBinding> out;
        if (!arr || !arr->is_array()) return out;
        for (const auto& item : arr->array()) {
            if (!item.is_array() || item.array().size() < 2) continue;
            const auto& elems = item.array();
            const std::string_view kind = elems[0].value().as_string_view();
            const auto binding_opt = elems[1].value().try_to<u32>();
            if (!binding_opt) continue;

            VkDescriptorType dtype = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            if (kind == "ubo") dtype = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            else if (kind == "ssbo") dtype = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            else if (kind == "sampler") dtype = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            else if (kind == "storage_image") dtype = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            else {
                rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: unknown kind '{}'", kind);
                continue;
            }

            VkShaderStageFlags bstage = stage;
            if (elems.size() >= 3 && elems[2].is_value()) {
                bstage = parse_stage(elems[2].value().as_string_view(), stage);
            }
            out.push_back(DescriptorBinding { *binding_opt, dtype, 1, bstage, nullptr, 0 });
        }
        return out;
    }

    /// 托管 DescriptorSetLayout + PipelineLayout + ComputePipeline 的一体化计算通道（仅接受 IOContext）
    class ComputePass {
    public:
        ComputePass() noexcept = default;
        ~ComputePass() { destroy(); }

        ComputePass(const ComputePass&) = delete;
        ComputePass& operator=(const ComputePass&) = delete;
        ComputePass(ComputePass&&) noexcept = default;
        ComputePass& operator=(ComputePass&&) noexcept = default;

        bool create(
            const Device& device,
            alib0::IOContext& shader_io,
            std::span<const DescriptorBinding> bindings,
            std::span<const VkPushConstantRange> push_ranges = {},
            Reporter rep = Reporter::silent()
        ) {
            destroy();
            DescriptorSetLayoutInfo dinfo;
            dinfo.bindings.assign(bindings.begin(), bindings.end());
            if (!m_set_layout.create(device, dinfo, rep)) return false;

            const VkDescriptorSetLayout sl = m_set_layout.handle();
            if (!m_layout.create(device, std::span<const VkDescriptorSetLayout>(&sl, 1), push_ranges, rep)) {
                destroy();
                return false;
            }
            if (!push_ranges.empty()) {
                m_push_stages = 0;
                for (const auto& r : push_ranges) m_push_stages |= r.stageFlags;
            }

            ShaderModule shader;
            if (!shader.create_from_io(device, shader_io, rep)) {
                destroy();
                return false;
            }

            ComputePipelineDesc desc {};
            desc.layout         = m_layout.handle();
            desc.compute_shader = shader.handle();
            if (!m_pipeline.create(device, desc, rep)) {
                destroy();
                return false;
            }
            return true;
        }

        bool create(
            const Device& device,
            alib0::IOContext&& shader_io,
            std::span<const DescriptorBinding> bindings,
            std::span<const VkPushConstantRange> push_ranges = {},
            Reporter rep = Reporter::silent()
        ) {
            return create(device, shader_io, bindings, push_ranges, rep);
        }

        void destroy() noexcept {
            m_pipeline.destroy();
            m_layout.destroy();
            m_set_layout.destroy();
            m_push_stages = VK_SHADER_STAGE_COMPUTE_BIT;
        }

        [[nodiscard]] inline bool valid() const noexcept { return m_pipeline.valid(); }
        [[nodiscard]] inline VkDescriptorSetLayout descriptor_set_layout() const noexcept { return m_set_layout.handle(); }
        [[nodiscard]] inline VkPipelineLayout pipeline_layout() const noexcept { return m_layout.handle(); }
        [[nodiscard]] inline VkPipeline handle() const noexcept { return m_pipeline.handle(); }

        inline void bind_descriptor_set(VkCommandBuffer cmd, VkDescriptorSet set, u32 first_set = 0) const noexcept {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline.handle());
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout.handle(), first_set, 1, &set, 0, nullptr);
        }

        inline void dispatch(VkCommandBuffer cmd, u32 gx, u32 gy = 1, u32 gz = 1) const noexcept {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline.handle());
            vkCmdDispatch(cmd, gx, gy, gz);
        }

        template<class PushT>
        inline void dispatch_with_push(
            VkCommandBuffer cmd,
            VkDescriptorSet set,
            const PushT& push,
            u32 gx,
            u32 gy = 1,
            u32 gz = 1
        ) const noexcept {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline.handle());
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout.handle(), 0, 1, &set, 0, nullptr);
            vkCmdPushConstants(cmd, m_layout.handle(), m_push_stages, 0, static_cast<u32>(sizeof(PushT)), &push);
            vkCmdDispatch(cmd, gx, gy, gz);
        }

    private:
        DescriptorSetLayout m_set_layout {};
        PipelineLayout m_layout {};
        ComputePipeline m_pipeline {};
        VkShaderStageFlags m_push_stages { VK_SHADER_STAGE_COMPUTE_BIT };
    };

    /// 托管 DescriptorSetLayout + PipelineLayout + GraphicsPipeline 的一体化图形通道（仅接受 IOContext）
    struct GraphicsPassDesc {
        VertexInputState vertex_input {};
        std::vector<DescriptorBinding> bindings {};
        std::vector<VkPushConstantRange> push_constants {};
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
        VkSampleCountFlagBits samples { VK_SAMPLE_COUNT_1_BIT };
        VkRenderPass render_pass { VK_NULL_HANDLE };
        u32 subpass { 0 };
        VkFormat color_format { VK_FORMAT_UNDEFINED };
        VkFormat depth_format { VK_FORMAT_UNDEFINED };
    };

    class GraphicsPass {
    public:
        GraphicsPass() noexcept = default;
        ~GraphicsPass() { destroy(); }

        GraphicsPass(const GraphicsPass&) = delete;
        GraphicsPass& operator=(const GraphicsPass&) = delete;
        GraphicsPass(GraphicsPass&&) noexcept = default;
        GraphicsPass& operator=(GraphicsPass&&) noexcept = default;

        bool create(
            const Device& device,
            alib0::IOContext& vert_io,
            alib0::IOContext& frag_io,
            const GraphicsPassDesc& desc,
            Reporter rep = Reporter::silent()
        ) {
            destroy();
            DescriptorSetLayoutInfo dinfo;
            dinfo.bindings = desc.bindings;
            if (!m_set_layout.create(device, dinfo, rep)) return false;

            const VkDescriptorSetLayout sl = m_set_layout.handle();
            if (!m_layout.create(device, std::span<const VkDescriptorSetLayout>(&sl, 1), desc.push_constants, rep)) {
                destroy();
                return false;
            }
            if (!desc.push_constants.empty()) {
                m_push_stages = 0;
                for (const auto& r : desc.push_constants) m_push_stages |= r.stageFlags;
            }

            ShaderModule vs;
            ShaderModule fs;
            if (!vs.create_from_io(device, vert_io, rep) || !fs.create_from_io(device, frag_io, rep)) {
                destroy();
                return false;
            }

            GraphicsPipelineDesc gp {};
            gp.layout              = m_layout.handle();
            gp.vertex_shader       = vs.handle();
            gp.fragment_shader     = fs.handle();
            gp.vertex_input        = desc.vertex_input;
            gp.topology            = desc.topology;
            gp.polygon_mode        = desc.polygon_mode;
            gp.cull_mode           = desc.cull_mode;
            gp.front_face          = desc.front_face;
            gp.depth_test          = desc.depth_test;
            gp.depth_write         = desc.depth_write;
            gp.depth_compare       = desc.depth_compare;
            gp.depth_bias_enable   = desc.depth_bias_enable;
            gp.depth_bias_constant = desc.depth_bias_constant;
            gp.depth_bias_slope    = desc.depth_bias_slope;
            gp.depth_only          = desc.depth_only;
            gp.blend_enable        = desc.blend_enable;
            gp.samples             = desc.samples;
            gp.render_pass         = desc.render_pass;
            gp.subpass             = desc.subpass;
            if (desc.render_pass == VK_NULL_HANDLE) {
                if (!desc.depth_only && desc.color_format != VK_FORMAT_UNDEFINED) {
                    gp.color_formats = { desc.color_format };
                }
                gp.depth_format = desc.depth_format;
            }

            if (!m_pipeline.create(device, gp, rep)) {
                destroy();
                return false;
            }
            return true;
        }

        bool create(
            const Device& device,
            alib0::IOContext&& vert_io,
            alib0::IOContext&& frag_io,
            const GraphicsPassDesc& desc,
            Reporter rep = Reporter::silent()
        ) {
            return create(device, vert_io, frag_io, desc, rep);
        }

        void destroy() noexcept {
            m_pipeline.destroy();
            m_layout.destroy();
            m_set_layout.destroy();
            m_push_stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        }

        [[nodiscard]] inline bool valid() const noexcept { return m_pipeline.valid(); }
        [[nodiscard]] inline VkDescriptorSetLayout descriptor_set_layout() const noexcept { return m_set_layout.handle(); }
        [[nodiscard]] inline VkPipelineLayout pipeline_layout() const noexcept { return m_layout.handle(); }
        [[nodiscard]] inline VkPipeline handle() const noexcept { return m_pipeline.handle(); }

        inline void bind(VkCommandBuffer cmd) const noexcept {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline.handle());
        }

        inline void bind_descriptor_set(VkCommandBuffer cmd, VkDescriptorSet set, u32 first_set = 0) const noexcept {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout.handle(), first_set, 1, &set, 0, nullptr);
        }

        template<class PushT>
        inline void push_constant(VkCommandBuffer cmd, const PushT& value, VkShaderStageFlags stages = 0) const noexcept {
            const VkShaderStageFlags st = stages ? stages : m_push_stages;
            vkCmdPushConstants(cmd, m_layout.handle(), st, 0, static_cast<u32>(sizeof(PushT)), &value);
        }

    private:
        DescriptorSetLayout m_set_layout {};
        PipelineLayout m_layout {};
        GraphicsPipeline m_pipeline {};
        VkShaderStageFlags m_push_stages { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT };
    };

} // namespace ave0
