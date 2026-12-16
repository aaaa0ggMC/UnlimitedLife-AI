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

    /// 解析简明 JSON 描述符绑定表，如 `[["ubo",0],["ssbo",12,"compute",4]]` 或 `{"stage":"fragment","bindings":[...]}`
    /// 支持数组元组 `[type, binding, (stage), (count)]` 与对象 `{"type":..., "binding":..., "stage":..., "count":...}`。
    /// 遇非法条目/未知类型/未知阶段时 fail-closed 返回空向量并通过 rep 报错。
    [[nodiscard]] inline std::vector<DescriptorBinding> parse_descriptor_bindings(
        std::string_view json_spec,
        VkShaderStageFlags default_stage = VK_SHADER_STAGE_FRAGMENT_BIT,
        Reporter rep = Reporter::silent()
    ) {
        const auto ascii_ieq = [](std::string_view a, std::string_view b) noexcept -> bool {
            if (a.size() != b.size()) return false;
            for (usize i = 0; i < a.size(); ++i) {
                unsigned char ca = static_cast<unsigned char>(a[i]);
                unsigned char cb = static_cast<unsigned char>(b[i]);
                if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
                if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
                if (ca != cb) return false;
            }
            return true;
        };
        const auto trim = [](std::string_view s) noexcept -> std::string_view {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.remove_prefix(1);
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.remove_suffix(1);
            return s;
        };
        const auto parse_stage_token = [&](std::string_view part, VkShaderStageFlags& flags) -> bool {
            part = trim(part);
            if (part.empty()) return true;
            if (ascii_ieq(part, "vertex") || ascii_ieq(part, "vert")) flags |= VK_SHADER_STAGE_VERTEX_BIT;
            else if (ascii_ieq(part, "fragment") || ascii_ieq(part, "frag")) flags |= VK_SHADER_STAGE_FRAGMENT_BIT;
            else if (ascii_ieq(part, "compute") || ascii_ieq(part, "comp")) flags |= VK_SHADER_STAGE_COMPUTE_BIT;
            else if (ascii_ieq(part, "geometry") || ascii_ieq(part, "geom")) flags |= VK_SHADER_STAGE_GEOMETRY_BIT;
            else if (ascii_ieq(part, "tess_control") || ascii_ieq(part, "tessellation_control") || ascii_ieq(part, "tesc")) {
                flags |= VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;
            } else if (ascii_ieq(part, "tess_eval") || ascii_ieq(part, "tessellation_evaluation") || ascii_ieq(part, "tese")) {
                flags |= VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
            } else if (ascii_ieq(part, "all_graphics")) flags |= VK_SHADER_STAGE_ALL_GRAPHICS;
            else if (ascii_ieq(part, "all")) flags |= VK_SHADER_STAGE_ALL;
            else {
                rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: unknown shader stage '{}'", part);
                return false;
            }
            return true;
        };
        const auto parse_stage_str = [&](std::string_view spec, VkShaderStageFlags fallback) -> std::optional<VkShaderStageFlags> {
            spec = trim(spec);
            if (spec.empty()) return fallback;
            VkShaderStageFlags flags = 0;
            usize pos = 0;
            while (pos < spec.size()) {
                while (pos < spec.size() && (spec[pos] == '|' || spec[pos] == '+' || spec[pos] == ',' ||
                                             spec[pos] == ' ' || spec[pos] == '\t' || spec[pos] == '\r' || spec[pos] == '\n')) {
                    ++pos;
                }
                if (pos >= spec.size()) break;
                usize end = pos;
                while (end < spec.size() && spec[end] != '|' && spec[end] != '+' && spec[end] != ',' &&
                       spec[end] != ' ' && spec[end] != '\t' && spec[end] != '\r' && spec[end] != '\n') {
                    ++end;
                }
                if (!parse_stage_token(spec.substr(pos, end - pos), flags)) return std::nullopt;
                pos = end;
            }
            return flags ? std::optional<VkShaderStageFlags>(flags) : std::nullopt;
        };
        const auto parse_stage_node = [&](const alib0::Data& node, VkShaderStageFlags fallback) -> std::optional<VkShaderStageFlags> {
            if (node.is_null()) return fallback;
            if (node.is_value()) {
                if (!node.value().is_string()) {
                    rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: stage must be string or array of strings");
                    return std::nullopt;
                }
                return parse_stage_str(node.value().as_string_view(), fallback);
            }
            if (node.is_array()) {
                const auto& a = node.array();
                if (a.empty()) return fallback;
                VkShaderStageFlags flags = 0;
                for (const auto& s : a) {
                    if (!s.is_value() || !s.value().is_string()) {
                        rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: stage array elements must be strings");
                        return std::nullopt;
                    }
                    auto part_flags = parse_stage_str(s.value().as_string_view(), 0);
                    if (!part_flags) return std::nullopt;
                    flags |= *part_flags;
                }
                return flags ? std::optional<VkShaderStageFlags>(flags) : std::nullopt;
            }
            rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: invalid stage node");
            return std::nullopt;
        };
        const auto parse_kind = [&](std::string_view kind) -> std::optional<VkDescriptorType> {
            kind = trim(kind);
            if (ascii_ieq(kind, "ubo") || ascii_ieq(kind, "uniform_buffer")) return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            if (ascii_ieq(kind, "dynamic_ubo") || ascii_ieq(kind, "ubo_dynamic") || ascii_ieq(kind, "uniform_buffer_dynamic")) {
                return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            }
            if (ascii_ieq(kind, "ssbo") || ascii_ieq(kind, "storage_buffer")) return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            if (ascii_ieq(kind, "dynamic_ssbo") || ascii_ieq(kind, "ssbo_dynamic") || ascii_ieq(kind, "storage_buffer_dynamic")) {
                return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
            }
            if (ascii_ieq(kind, "sampler") || ascii_ieq(kind, "combined_image_sampler")) return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            if (ascii_ieq(kind, "image") || ascii_ieq(kind, "storage_image")) return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: unknown kind '{}'", kind);
            return std::nullopt;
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
            if (auto it = obj.find("stage"); it != obj.end()) {
                auto st = parse_stage_node(it->second, stage);
                if (!st) return {};
                stage = *st;
            }
            if (auto it = obj.find("bindings"); it != obj.end() && it->second.is_array()) {
                arr = &it->second;
            } else {
                rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: object spec missing 'bindings' array");
                return {};
            }
        }

        if (!arr || !arr->is_array()) {
            rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: root spec must be array or object");
            return {};
        }

        std::vector<DescriptorBinding> out;
        out.reserve(arr->array().size());
        for (usize item_idx = 0; item_idx < arr->array().size(); ++item_idx) {
            const auto& item = arr->array()[item_idx];
            if (item.is_array()) {
                const auto& elems = item.array();
                if (elems.size() < 2 || elems.size() > 4 || !elems[0].is_value()) {
                    rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: array item must have 2..4 elements");
                    return {};
                }
                const auto dtype_opt = parse_kind(elems[0].value().as_string_view());
                if (!dtype_opt) return {};

                u32 binding_idx = static_cast<u32>(item_idx);
                VkShaderStageFlags bstage = stage;
                u32 count = 1;

                // 支持 2 元简写 `["ssbo", "compute"]`（自动使用数组下标作为 binding）
                if (elems.size() == 2 && ((elems[1].is_value() && elems[1].value().is_string()) || elems[1].is_array())) {
                    auto st = parse_stage_node(elems[1], stage);
                    if (!st) return {};
                    bstage = *st;
                } else {
                    if (!elems[1].is_value()) {
                        rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: invalid binding index");
                        return {};
                    }
                    const auto binding_opt = elems[1].value().try_to<u32>();
                    if (!binding_opt) {
                        rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: invalid binding index");
                        return {};
                    }
                    binding_idx = *binding_opt;

                    if (elems.size() >= 3) {
                        if (elems[2].is_value() && elems[2].value().is_int()) {
                            auto c = elems[2].value().try_to<u32>();
                            if (!c || *c == 0) {
                                rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: descriptor count must be > 0");
                                return {};
                            }
                            count = *c;
                        } else {
                            auto st = parse_stage_node(elems[2], stage);
                            if (!st) return {};
                            bstage = *st;
                        }
                    }
                    if (elems.size() >= 4) {
                        if (!elems[3].is_value()) {
                            rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: invalid descriptor count");
                            return {};
                        }
                        auto c = elems[3].value().try_to<u32>();
                        if (!c || *c == 0) {
                            rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: descriptor count must be > 0");
                            return {};
                        }
                        count = *c;
                    }
                }
                out.push_back(DescriptorBinding { binding_idx, *dtype_opt, count, bstage, nullptr, 0 });
            } else if (item.is_object()) {
                const auto& obj = item.object();
                auto it_type = obj.find("type");
                if (it_type == obj.end()) it_type = obj.find("kind");
                auto it_bind = obj.find("binding");
                if (it_type == obj.end() || !it_type->second.is_value() ||
                    it_bind == obj.end() || !it_bind->second.is_value()) {
                    rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: object item requires 'type' and 'binding'");
                    return {};
                }
                const auto dtype_opt = parse_kind(it_type->second.value().as_string_view());
                const auto binding_opt = it_bind->second.value().try_to<u32>();
                if (!dtype_opt || !binding_opt) {
                    if (!binding_opt) rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: invalid binding index");
                    return {};
                }
                VkShaderStageFlags bstage = stage;
                if (auto it_st = obj.find("stage"); it_st != obj.end()) {
                    auto st = parse_stage_node(it_st->second, stage);
                    if (!st) return {};
                    bstage = *st;
                }
                u32 count = 1;
                if (auto it_cnt = obj.find("count"); it_cnt != obj.end()) {
                    if (!it_cnt->second.is_value()) {
                        rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: invalid 'count' value");
                        return {};
                    }
                    auto c = it_cnt->second.value().try_to<u32>();
                    if (!c || *c == 0) {
                        rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: descriptor count must be > 0");
                        return {};
                    }
                    count = *c;
                }
                out.push_back(DescriptorBinding { *binding_opt, *dtype_opt, count, bstage, nullptr, 0 });
            } else {
                rep.report(ErrorAve::InvalidArgument, "parse_descriptor_bindings: unsupported binding entry type");
                return {};
            }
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
            if (!shader.load(device, shader_io, rep)) {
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
        const VkSpecializationInfo* vertex_specialization { nullptr };
        const VkSpecializationInfo* fragment_specialization { nullptr };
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
            if (!vs.load(device, vert_io, rep)) {
                destroy();
                return false;
            }
            if (frag_io.is_open()) {
                if (!fs.load(device, frag_io, rep)) {
                    destroy();
                    return false;
                }
            } else if (!desc.depth_only) {
                rep.report(ErrorAve::VkCreateShaderModule,
                    "GraphicsPass::create: fragment IOContext is not open for non-depth-only pass");
                destroy();
                return false;
            }

            GraphicsPipelineDesc gp {};
            gp.layout              = m_layout.handle();
            gp.vertex_shader           = vs.handle();
            gp.fragment_shader         = fs.handle();
            gp.vertex_specialization   = desc.vertex_specialization;
            gp.fragment_specialization = desc.fragment_specialization;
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
