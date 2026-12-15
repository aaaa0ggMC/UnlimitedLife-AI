#pragma once

#include <ave0/ave0.h>
#include <alib0/data.h>
#include <alib0/data/reflect.h>
#include <alib0/io.h>
#include <alib0/log.h>
#include <alib0/clock.h>
#include <alib0/storage.h>

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fog_bridge {

    using Reporter = alib0::Reporter;

    template<class... Args>
    [[noreturn]] inline void panicf(std::format_string<Args...> fmt, Args&&... args) {
        throw std::runtime_error(std::format(fmt, std::forward<Args>(args)...));
    }

    struct LoadConfigResult {
        bool success { false };
        std::vector<std::string> recorded_errors {};
    };

    inline std::string format_load_result(const LoadConfigResult& res) {
        if (res.success) return "ok";
        if (res.recorded_errors.empty()) return "unknown error";
        std::string out;
        for (std::size_t i = 0; i < res.recorded_errors.size(); ++i) {
            if (i > 0) out += "; ";
            out += res.recorded_errors[i];
        }
        return out;
    }

    template<class T>
    [[nodiscard]] inline LoadConfigResult load_config_from_file(std::string_view path, T& out) {
        LoadConfigResult res;
        alib0::Error err;
        alib0::Reporter rep(err);

        auto entry = alib0::load_entry(path, rep);
        if (!entry.valid()) {
            res.recorded_errors.push_back(std::format("Cannot open '{}'", path));
            return res;
        }
        auto io = entry.open(alib0::OpenMode::Read, alib0::IOBackend::Mixed, rep);
        if (!io.is_open()) {
            res.recorded_errors.push_back(std::format("Cannot open IOContext for '{}'", path));
            return res;
        }

        alib0::Data doc;
        if (!doc.load(io, alib0::data::JSON{}, rep)) {
            for (const auto& rec : err.records) {
                res.recorded_errors.push_back(std::string(rec.message));
            }
            if (res.recorded_errors.empty()) {
                res.recorded_errors.push_back(std::format("JSON parse failed for '{}'", path));
            }
            return res;
        }

        err.clear();
        alib0::Validator validator;
        if (!validator.validate(doc, alib0::compiled_schema_v<T>, rep)) {
            for (const auto& rec : err.records) {
                res.recorded_errors.push_back(std::string(rec.message));
            }
            if (res.recorded_errors.empty()) {
                res.recorded_errors.push_back(std::format("Schema validation failed for '{}'", path));
            }
            return res;
        }

        err.clear();
        if (!alib0::from_data(out, doc, rep)) {
            for (const auto& rec : err.records) {
                res.recorded_errors.push_back(std::string(rec.message));
            }
            if (res.recorded_errors.empty()) {
                res.recorded_errors.push_back(std::format("Deserialization failed for '{}'", path));
            }
            return res;
        }

        res.success = true;
        return res;
    }

    // ==================== Descriptor Binding JSON Helper ====================

    enum class ShaderStage : VkShaderStageFlags {
        vertex   = VK_SHADER_STAGE_VERTEX_BIT,
        fragment = VK_SHADER_STAGE_FRAGMENT_BIT,
        compute  = VK_SHADER_STAGE_COMPUTE_BIT,
    };

    inline VkShaderStageFlags parse_stage_mask(std::string_view spec, VkShaderStageFlags fallback) {
        if (spec.empty()) return fallback;
        VkShaderStageFlags flags = 0;
        std::size_t pos = 0;
        while (pos < spec.size()) {
            std::size_t bar = spec.find('|', pos);
            std::string_view part = (bar == std::string_view::npos) ? spec.substr(pos) : spec.substr(pos, bar - pos);
            if (part == "vertex") flags |= VK_SHADER_STAGE_VERTEX_BIT;
            else if (part == "fragment") flags |= VK_SHADER_STAGE_FRAGMENT_BIT;
            else if (part == "compute") flags |= VK_SHADER_STAGE_COMPUTE_BIT;
            else if (part == "all") flags |= VK_SHADER_STAGE_ALL;
            if (bar == std::string_view::npos) break;
            pos = bar + 1;
        }
        return flags ? flags : fallback;
    }

    inline VkDescriptorType parse_desc_type(std::string_view kind) {
        if (kind == "ubo") return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        if (kind == "ssbo") return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (kind == "sampler") return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        if (kind == "storage_image") return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        panicf("Unknown descriptor binding kind '{}'", kind);
    }

    inline std::vector<VkDescriptorSetLayoutBinding> parse_descriptor_bindings(
        std::string_view json_spec,
        ShaderStage default_stage = ShaderStage::fragment
    ) {
        alib0::Error err;
        alib0::Reporter rep(err);
        alib0::IOContext io = alib0::IOContext::from_memory_view(json_spec);
        alib0::Data doc;
        if (!doc.load(io, alib0::data::JSON{}, rep)) {
            panicf("Failed to parse descriptor bindings JSON");
        }

        VkShaderStageFlags stage = static_cast<VkShaderStageFlags>(default_stage);
        const alib0::Data* arr = &doc;
        if (doc.is_object()) {
            const auto& obj = doc.object();
            if (auto it = obj.find("stage"); it != obj.end() && it->second.is_value()) {
                stage = parse_stage_mask(it->second.value().as_string_view(), stage);
            }
            if (auto it = obj.find("bindings"); it != obj.end() && it->second.is_array()) {
                arr = &it->second;
            }
        }

        std::vector<VkDescriptorSetLayoutBinding> out;
        if (!arr || !arr->is_array()) return out;
        for (const auto& item : arr->array()) {
            if (!item.is_array() || item.array().size() < 2) continue;
            const auto& elems = item.array();
            const std::string_view kind = elems[0].value().as_string_view();
            const auto binding_opt = elems[1].value().try_to<std::uint32_t>();
            if (!binding_opt) continue;
            VkShaderStageFlags bstage = stage;
            if (elems.size() >= 3 && elems[2].is_value()) {
                bstage = parse_stage_mask(elems[2].value().as_string_view(), stage);
            }
            VkDescriptorSetLayoutBinding b {};
            b.binding = *binding_opt;
            b.descriptorType = parse_desc_type(kind);
            b.descriptorCount = 1;
            b.stageFlags = bstage;
            out.push_back(b);
        }
        return out;
    }

    // ==================== IO Helper (IOContext-first) ====================

    inline ave0::ShaderModule load_shader_from_path(const ave0::Device& device, std::string_view path) {
        alib0::Error err;
        alib0::Reporter rep(err);
        auto entry = alib0::load_entry(path, rep);
        if (!entry.valid()) panicf("Cannot open shader '{}'", path);
        auto io = entry.open(alib0::OpenMode::Read, alib0::IOBackend::Mixed, rep);
        if (!io.is_open()) panicf("Cannot open shader IOContext '{}'", path);
        ave0::ShaderModule mod;
        if (!mod.create_from_io(device, io, rep)) {
            panicf("Cannot create ShaderModule from '{}'", path);
        }
        return mod;
    }

    inline std::shared_ptr<ave0::Image> load_image_from_path(
        const ave0::Device& device,
        const ave0::UploadContext& upload,
        std::string_view path,
        VkFormat format = VK_FORMAT_R8G8B8A8_SRGB
    ) {
        alib0::Error err;
        alib0::Reporter rep(err);
        auto entry = alib0::load_entry(path, rep);
        if (!entry.valid()) return nullptr;
        auto io = entry.open(alib0::OpenMode::Read, alib0::IOBackend::Mixed, rep);
        if (!io.is_open()) return nullptr;
        auto img = std::make_shared<ave0::Image>(
            ave0::Image::create_from_io(device, upload, io, format, rep)
        );
        if (!img->valid()) return nullptr;
        return img;
    }

    // ==================== Barrier Helpers ====================

    struct MemoryBarrierDesc {
        VkPipelineStageFlags src_stage { VK_PIPELINE_STAGE_ALL_COMMANDS_BIT };
        VkAccessFlags src_access { 0 };
        VkPipelineStageFlags dst_stage { VK_PIPELINE_STAGE_ALL_COMMANDS_BIT };
        VkAccessFlags dst_access { 0 };
    };

    inline void memory_barrier(VkCommandBuffer cmd, const MemoryBarrierDesc& d) noexcept {
        ave0::UploadContext::cmd_memory_barrier(cmd, d.src_stage, d.src_access, d.dst_stage, d.dst_access);
    }

    struct ImageBarrierDesc {
        VkImage image { VK_NULL_HANDLE };
        VkImageLayout old_layout { VK_IMAGE_LAYOUT_UNDEFINED };
        VkImageLayout new_layout { VK_IMAGE_LAYOUT_GENERAL };
        VkPipelineStageFlags src_stage { VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT };
        VkAccessFlags src_access { 0 };
        VkPipelineStageFlags dst_stage { VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT };
        VkAccessFlags dst_access { 0 };
        VkImageSubresourceRange subresource_range { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    };

    inline void image_barrier(VkCommandBuffer cmd, const ImageBarrierDesc& d) noexcept {
        VkImageMemoryBarrier b {};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcAccessMask = d.src_access;
        b.dstAccessMask = d.dst_access;
        b.oldLayout = d.old_layout;
        b.newLayout = d.new_layout;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = d.image;
        b.subresourceRange = d.subresource_range;
        vkCmdPipelineBarrier(cmd, d.src_stage, d.dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
    }

    // ==================== GPU Wrappers over ave0 ====================

    /// 包装 ave0::Buffer + LinearBufferArena（支持 Staging 分片上传与直接映射写入）
    struct GpuBuffer {
        const ave0::Device* device { nullptr };
        ave0::Buffer buf;
        ave0::LinearBufferArena arena;

        GpuBuffer() = default;

        bool create(
            const ave0::Device& dev,
            VkDeviceSize size,
            VkBufferUsageFlags usage,
            ave0::MemoryUsage mem_usage,
            bool persistent_map = false
        ) {
            device = &dev;
            ave0::BufferCreateInfo ci {};
            ci.size = size;
            ci.usage = usage;
            ci.memory_usage = mem_usage;
            ci.persistent_map = persistent_map;
            if (!buf.create(dev, ci)) return false;
            arena = ave0::LinearBufferArena(buf.handle(), size, 0);
            return true;
        }

        [[nodiscard]] VkBuffer handle() const noexcept { return buf.handle(); }
        [[nodiscard]] VkDeviceSize size() const noexcept { return buf.size(); }
        [[nodiscard]] bool valid() const noexcept { return buf.valid(); }

        template<class T>
        bool upload(const T& value) {
            return buf.write(&value, sizeof(T), 0);
        }

        template<class T>
        bool upload_span(std::span<const T> items) {
            return buf.write(items.data(), static_cast<VkDeviceSize>(items.size_bytes()), 0);
        }

        template<class T>
        bool upload_vec(const std::vector<T>& items) {
            if (items.empty()) return true;
            return upload_span(std::span<const T>(items.data(), items.size()));
        }

        template<class T>
        ave0::BufferSlice alloc_and_upload(
            const std::vector<T>& items,
            const ave0::UploadContext& upload_ctx
        ) {
            const VkDeviceSize bytes = static_cast<VkDeviceSize>(items.size()) * sizeof(T);
            auto slice_opt = arena.allocate(bytes, 16);
            if (!slice_opt) panicf("GpuBuffer arena out of space (need {} bytes)", bytes);
            if (!upload_ctx.upload_buffer(items.data(), bytes, buf, slice_opt->offset)) {
                panicf("GpuBuffer upload_buffer failed ({} bytes)", bytes);
            }
            return *slice_opt;
        }
    };

    /// 包装 ave0::DescriptorSetLayout + ave0::PipelineLayout + ave0::ComputePipeline
    struct ComputePass {
        ave0::DescriptorSetLayout set_layout;
        ave0::PipelineLayout layout;
        ave0::ComputePipeline pipeline;
        VkShaderStageFlags push_stages { VK_SHADER_STAGE_COMPUTE_BIT };

        bool create(
            const ave0::Device& device,
            std::string_view spv_path,
            std::span<const VkDescriptorSetLayoutBinding> bindings,
            std::span<const VkPushConstantRange> push_ranges = {}
        ) {
            ave0::DescriptorSetLayoutInfo dinfo;
            for (const auto& b : bindings) {
                dinfo.bindings.push_back(ave0::DescriptorBinding {
                    b.binding, b.descriptorType, b.descriptorCount, b.stageFlags, nullptr, 0
                });
            }
            if (!set_layout.create(device, dinfo)) return false;

            const VkDescriptorSetLayout sl = set_layout.handle();
            if (!layout.create(device, std::span<const VkDescriptorSetLayout>(&sl, 1), push_ranges)) {
                return false;
            }
            if (!push_ranges.empty()) push_stages = push_ranges.front().stageFlags;

            auto shader = load_shader_from_path(device, spv_path);
            ave0::ComputePipelineDesc desc {};
            desc.layout = layout.handle();
            desc.compute_shader = shader.handle();
            return pipeline.create(device, desc);
        }

        [[nodiscard]] VkDescriptorSetLayout descriptor_set_layout() const noexcept { return set_layout.handle(); }
        [[nodiscard]] VkPipelineLayout pipeline_layout() const noexcept { return layout.handle(); }

        void bind_descriptor_set(VkCommandBuffer cmd, VkDescriptorSet set) const noexcept {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.handle());
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout.handle(), 0, 1, &set, 0, nullptr);
        }

        void dispatch(VkCommandBuffer cmd, ave0::u32 gx, ave0::u32 gy = 1, ave0::u32 gz = 1) const noexcept {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.handle());
            vkCmdDispatch(cmd, gx, gy, gz);
        }

        template<class PushT>
        void dispatch_with_push(
            VkCommandBuffer cmd,
            VkDescriptorSet set,
            const PushT& push,
            ave0::u32 gx,
            ave0::u32 gy = 1,
            ave0::u32 gz = 1
        ) const noexcept {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline.handle());
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout.handle(), 0, 1, &set, 0, nullptr);
            vkCmdPushConstants(cmd, layout.handle(), push_stages, 0, static_cast<ave0::u32>(sizeof(PushT)), &push);
            vkCmdDispatch(cmd, gx, gy, gz);
        }
    };

    /// 包装 ave0::DescriptorSetLayout + ave0::PipelineLayout + ave0::GraphicsPipeline
    struct GraphicsPass {
        ave0::DescriptorSetLayout set_layout;
        ave0::PipelineLayout layout;
        ave0::GraphicsPipeline pipeline;
        VkShaderStageFlags push_stages { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT };

        bool create(
            const ave0::Device& device,
            std::string_view vert_spv,
            std::string_view frag_spv,
            const ave0::VertexInputState& vertex_input,
            std::span<const VkDescriptorSetLayoutBinding> bindings,
            std::span<const VkPushConstantRange> push_ranges,
            VkCullModeFlags cull_mode,
            VkFrontFace front_face,
            bool depth_test,
            bool depth_write,
            VkCompareOp depth_compare,
            bool blend_enable,
            bool depth_only,
            bool depth_bias,
            float depth_bias_const,
            float depth_bias_slope,
            VkRenderPass render_pass,
            VkFormat color_format,
            VkFormat depth_format
        ) {
            ave0::DescriptorSetLayoutInfo dinfo;
            for (const auto& b : bindings) {
                dinfo.bindings.push_back(ave0::DescriptorBinding {
                    b.binding, b.descriptorType, b.descriptorCount, b.stageFlags, nullptr, 0
                });
            }
            if (!set_layout.create(device, dinfo)) return false;

            const VkDescriptorSetLayout sl = set_layout.handle();
            if (!layout.create(device, std::span<const VkDescriptorSetLayout>(&sl, 1), push_ranges)) {
                return false;
            }
            if (!push_ranges.empty()) {
                push_stages = 0;
                for (const auto& r : push_ranges) push_stages |= r.stageFlags;
            }

            auto vs = load_shader_from_path(device, vert_spv);
            auto fs = load_shader_from_path(device, frag_spv);

            ave0::GraphicsPipelineDesc desc {};
            desc.layout = layout.handle();
            desc.vertex_shader = vs.handle();
            desc.fragment_shader = fs.handle();
            desc.vertex_input = vertex_input;
            desc.cull_mode = cull_mode;
            desc.front_face = front_face;
            desc.depth_test = depth_test;
            desc.depth_write = depth_write;
            desc.depth_compare = depth_compare;
            desc.blend_enable = blend_enable;
            desc.depth_only = depth_only;
            desc.depth_bias_enable = depth_bias;
            desc.depth_bias_constant = depth_bias_const;
            desc.depth_bias_slope = depth_bias_slope;
            desc.render_pass = render_pass;
            if (render_pass == VK_NULL_HANDLE) {
                if (!depth_only && color_format != VK_FORMAT_UNDEFINED) {
                    desc.color_formats = { color_format };
                }
                desc.depth_format = depth_format;
            }
            return pipeline.create(device, desc);
        }

        [[nodiscard]] VkDescriptorSetLayout descriptor_set_layout() const noexcept { return set_layout.handle(); }
        [[nodiscard]] VkPipelineLayout pipeline_layout() const noexcept { return layout.handle(); }

        void bind(VkCommandBuffer cmd) const noexcept {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
        }

        void bind_descriptor_set(VkCommandBuffer cmd, VkDescriptorSet set, ave0::u32 first_set = 0) const noexcept {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout.handle(), first_set, 1, &set, 0, nullptr);
        }

        template<class PushT>
        void push_constant(VkCommandBuffer cmd, const PushT& value, VkShaderStageFlags stages = 0) const noexcept {
            const VkShaderStageFlags st = stages ? stages : push_stages;
            vkCmdPushConstants(cmd, layout.handle(), st, 0, static_cast<ave0::u32>(sizeof(PushT)), &value);
        }
    };

    /// 深度-only Shadow RenderPass + 每张交换链图像的 Framebuffer
    struct DepthPass {
        VkRenderPass render_pass { VK_NULL_HANDLE };
        VkDevice device { VK_NULL_HANDLE };
        VkExtent2D extent { 0, 0 };
        std::vector<ave0::Framebuffer> framebuffers;
        const ave0::Swapchain* owner_swapchain { nullptr };

        DepthPass() = default;
        ~DepthPass() { destroy(); }
        DepthPass(const DepthPass&) = delete;
        DepthPass& operator=(const DepthPass&) = delete;

        void destroy() noexcept {
            framebuffers.clear();
            if (render_pass != VK_NULL_HANDLE && device != VK_NULL_HANDLE) {
                vkDestroyRenderPass(device, render_pass, nullptr);
                render_pass = VK_NULL_HANDLE;
            }
        }

        bool create(
            const ave0::Device& dev,
            const ave0::Swapchain* sw,
            VkFormat depth_format,
            VkExtent2D ext,
            std::span<const VkImageView> views
        ) {
            destroy();
            device = dev.handle();
            extent = ext;
            owner_swapchain = sw;

            VkAttachmentDescription depth_att {};
            depth_att.format = depth_format;
            depth_att.samples = VK_SAMPLE_COUNT_1_BIT;
            depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depth_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            depth_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            depth_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depth_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            depth_att.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

            VkAttachmentReference depth_ref { 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

            VkSubpassDescription subpass {};
            subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpass.pDepthStencilAttachment = &depth_ref;

            std::array<VkSubpassDependency, 2> deps {};
            deps[0] = {
                VK_SUBPASS_EXTERNAL, 0,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0
            };
            deps[1] = {
                0, VK_SUBPASS_EXTERNAL,
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, 0
            };

            VkRenderPassCreateInfo rpci {};
            rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            rpci.attachmentCount = 1;
            rpci.pAttachments = &depth_att;
            rpci.subpassCount = 1;
            rpci.pSubpasses = &subpass;
            rpci.dependencyCount = static_cast<ave0::u32>(deps.size());
            rpci.pDependencies = deps.data();

            if (vkCreateRenderPass(device, &rpci, nullptr, &render_pass) != VK_SUCCESS) {
                return false;
            }

            framebuffers.resize(views.size());
            for (std::size_t i = 0; i < views.size(); ++i) {
                if (!framebuffers[i].create(dev, render_pass, std::span<const VkImageView>(&views[i], 1), ext)) {
                    destroy();
                    return false;
                }
            }
            return true;
        }

        void begin(VkCommandBuffer cmd, unsigned image_index) const noexcept {
            VkClearValue clear {};
            clear.depthStencil = { 1.0f, 0 };
            VkRenderPassBeginInfo bi {};
            bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            bi.renderPass = render_pass;
            bi.framebuffer = framebuffers.at(image_index).handle();
            bi.renderArea.offset = { 0, 0 };
            bi.renderArea.extent = extent;
            bi.clearValueCount = 1;
            bi.pClearValues = &clear;
            vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);

            VkViewport vp { 0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f };
            VkRect2D sc { { 0, 0 }, extent };
            vkCmdSetViewport(cmd, 0, 1, &vp);
            vkCmdSetScissor(cmd, 0, 1, &sc);
        }

        void end(VkCommandBuffer cmd) const noexcept {
            vkCmdEndRenderPass(cmd);
        }
    };

    /// 帧录制上下文：封装 acquire -> pre-pass -> begin render -> draw -> end -> submit -> present
    class FrameRecorder {
    public:
        FrameRecorder(
            ave0::RenderProfile& profile,
            ave0::u32 frame_slot,
            ave0::u32 image_index,
            VkCommandBuffer cmd,
            VkResult acquire_res
        ) noexcept
            : m_profile(&profile)
            , m_frame_slot(frame_slot)
            , m_image_index(image_index)
            , m_cmd(cmd)
            , m_result(acquire_res) {}

        [[nodiscard]] bool valid() const noexcept {
            return m_result == VK_SUCCESS || m_result == VK_SUBOPTIMAL_KHR;
        }
        [[nodiscard]] ave0::u32 image_index() const noexcept { return m_image_index; }
        [[nodiscard]] VkCommandBuffer cmd() const noexcept { return m_cmd; }
        [[nodiscard]] VkResult result() const noexcept { return m_result; }

        template<class PrePassFn>
        void begin(float r, float g, float b, float a, PrePassFn&& pre_pass) {
            if (!valid()) return;
            vkResetCommandBuffer(m_cmd, 0);
            VkCommandBufferBeginInfo bi {};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (vkBeginCommandBuffer(m_cmd, &bi) != VK_SUCCESS) {
                m_result = VK_ERROR_UNKNOWN;
                return;
            }

            pre_pass(m_cmd);

            const auto& dev = m_profile->device();
            const auto& sw = m_profile->swapchain();
            const VkExtent2D ext = sw.extent();

            if (dev.using_dynamic_rendering()) {
                // Transition swapchain image UNDEFINED -> COLOR_ATTACHMENT_OPTIMAL
                image_barrier(m_cmd, {
                    .image = sw.images().at(m_image_index),
                    .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
                    .new_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    .src_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                    .src_access = 0,
                    .dst_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                    .dst_access = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    .subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
                });
                // Transition depth image UNDEFINED -> DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                image_barrier(m_cmd, {
                    .image = m_profile->depth_image().handle(),
                    .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
                    .new_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                    .src_stage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                    .src_access = 0,
                    .dst_stage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                    .dst_access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                    .subresource_range = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 }
                });

                VkRenderingAttachmentInfo color_att {};
                color_att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                color_att.imageView = sw.views().at(m_image_index).handle();
                color_att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                color_att.clearValue.color = { { r, g, b, a } };

                VkRenderingAttachmentInfo depth_att {};
                depth_att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                depth_att.imageView = m_profile->depth_image().view();
                depth_att.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                depth_att.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                depth_att.clearValue.depthStencil = { 1.0f, 0 };

                VkRenderingInfo ri {};
                ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
                ri.renderArea = { { 0, 0 }, ext };
                ri.layerCount = 1;
                ri.colorAttachmentCount = 1;
                ri.pColorAttachments = &color_att;
                ri.pDepthAttachment = &depth_att;
                dev.cmd_begin_rendering(m_cmd, ri);
            } else {
                std::array<VkClearValue, 2> clears {};
                clears[0].color = { { r, g, b, a } };
                clears[1].depthStencil = { 1.0f, 0 };
                VkRenderPassBeginInfo rpbi {};
                rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
                rpbi.renderPass = m_profile->render_pass().handle();
                rpbi.framebuffer = m_profile->framebuffers().at(m_image_index).handle();
                rpbi.renderArea = { { 0, 0 }, ext };
                rpbi.clearValueCount = static_cast<ave0::u32>(clears.size());
                rpbi.pClearValues = clears.data();
                vkCmdBeginRenderPass(m_cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            }

            VkViewport vp { 0.0f, 0.0f, static_cast<float>(ext.width), static_cast<float>(ext.height), 0.0f, 1.0f };
            VkRect2D sc { { 0, 0 }, ext };
            vkCmdSetViewport(m_cmd, 0, 1, &vp);
            vkCmdSetScissor(m_cmd, 0, 1, &sc);
            m_began = true;
        }

        void bind_pipeline(const GraphicsPass& pass) noexcept {
            m_bound = &pass;
            pass.bind(m_cmd);
        }

        void bind_descriptor_set(ave0::u32 set_idx, VkDescriptorSet set) noexcept {
            if (m_bound) m_bound->bind_descriptor_set(m_cmd, set, set_idx);
        }

        template<class PushT>
        void push_constant(const PushT& value) noexcept {
            if (m_bound) m_bound->push_constant(m_cmd, value);
        }

        void bind_vertex_buffer(const ave0::BufferSlice& slice) noexcept {
            const VkBuffer b = slice.buffer;
            const VkDeviceSize off = slice.offset;
            vkCmdBindVertexBuffers(m_cmd, 0, 1, &b, &off);
        }

        template<class IndexT = std::uint32_t>
        void bind_index_buffer(const ave0::BufferSlice& slice) noexcept {
            constexpr VkIndexType idx_type = (sizeof(IndexT) == 2) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
            vkCmdBindIndexBuffer(m_cmd, slice.buffer, slice.offset, idx_type);
        }

        void draw_indexed(ave0::u32 index_count, ave0::u32 instance_count = 1) noexcept {
            vkCmdDrawIndexed(m_cmd, index_count, instance_count, 0, 0, 0);
        }

        void end() {
            if (!m_began) return;
            m_began = false;
            const auto& dev = m_profile->device();
            const auto& sw = m_profile->swapchain();

            if (dev.using_dynamic_rendering()) {
                dev.cmd_end_rendering(m_cmd);
                image_barrier(m_cmd, {
                    .image = sw.images().at(m_image_index),
                    .old_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    .new_layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                    .src_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                    .src_access = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    .dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                    .dst_access = 0,
                    .subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
                });
            } else {
                vkCmdEndRenderPass(m_cmd);
            }

            if (vkEndCommandBuffer(m_cmd) != VK_SUCCESS) {
                m_result = VK_ERROR_UNKNOWN;
                return;
            }

            const auto& sync = m_profile->sync().frame(m_frame_slot);
            m_profile->sync().reset_frame(m_frame_slot);

            const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            VkSubmitInfo si {};
            si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.waitSemaphoreCount = 1;
            si.pWaitSemaphores = &sync.image_available;
            si.pWaitDstStageMask = &wait_stage;
            si.commandBufferCount = 1;
            si.pCommandBuffers = &m_cmd;
            si.signalSemaphoreCount = 1;
            si.pSignalSemaphores = &sync.render_finished;

            m_result = vkQueueSubmit(dev.graphics_queue(), 1, &si, sync.in_flight);
            if (m_result != VK_SUCCESS) return;

            const VkSwapchainKHR swap_handle = sw.handle();
            VkPresentInfoKHR pi {};
            pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
            pi.waitSemaphoreCount = 1;
            pi.pWaitSemaphores = &sync.render_finished;
            pi.swapchainCount = 1;
            pi.pSwapchains = &swap_handle;
            pi.pImageIndices = &m_image_index;
            m_result = vkQueuePresentKHR(dev.present_queue(), &pi);
        }

    private:
        ave0::RenderProfile* m_profile { nullptr };
        ave0::u32 m_frame_slot { 0 };
        ave0::u32 m_image_index { 0 };
        VkCommandBuffer m_cmd { VK_NULL_HANDLE };
        VkResult m_result { VK_ERROR_UNKNOWN };
        const GraphicsPass* m_bound { nullptr };
        bool m_began { false };
    };

    /// 辅助：检查物理设备某格式是否支持指定特性
    inline bool supports_format(const ave0::Device& dev, VkFormat fmt, VkFormatFeatureFlags required) noexcept {
        VkFormatProperties props {};
        vkGetPhysicalDeviceFormatProperties(dev.physical_device().handle(), fmt, &props);
        return (props.optimalTilingFeatures & required) == required;
    }

    inline bool queue_family_supports(const ave0::Device& dev, ave0::u32 family, VkQueueFlags flags) {
        ave0::u32 count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(dev.physical_device().handle(), &count, nullptr);
        std::vector<VkQueueFamilyProperties> props(count);
        vkGetPhysicalDeviceQueueFamilyProperties(dev.physical_device().handle(), &count, props.data());
        if (family >= props.size()) return false;
        return (props[family].queueFlags & flags) == flags;
    }

    inline ave0::u32 queue_timestamp_valid_bits(const ave0::Device& dev, ave0::u32 family) {
        ave0::u32 count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(dev.physical_device().handle(), &count, nullptr);
        std::vector<VkQueueFamilyProperties> props(count);
        vkGetPhysicalDeviceQueueFamilyProperties(dev.physical_device().handle(), &count, props.data());
        if (family >= props.size()) return 0;
        return props[family].timestampValidBits;
    }

    inline VkPhysicalDeviceLimits device_limits(const ave0::Device& dev) noexcept {
        return dev.physical_device().info().properties.limits;
    }

    /// 辅助：上传 3D 图像数据到 ave0::Image
    inline bool upload_3d_image(
        const ave0::Device& dev,
        const ave0::UploadContext& upload,
        const void* pixels,
        VkDeviceSize byte_size,
        ave0::Image& dst_image,
        VkExtent3D extent,
        VkPipelineStageFlags final_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
    ) {
        ave0::Buffer staging = ave0::Buffer::create_staging(dev, byte_size);
        if (!staging.valid() || !staging.write(pixels, byte_size, 0)) return false;

        return upload.submit_immediate([&](VkCommandBuffer cmd) {
            image_barrier(cmd, {
                .image = dst_image.handle(),
                .old_layout = VK_IMAGE_LAYOUT_UNDEFINED,
                .new_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                .src_access = 0,
                .dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT,
                .dst_access = VK_ACCESS_TRANSFER_WRITE_BIT,
                .subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
            });

            VkBufferImageCopy region {};
            region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            region.imageExtent = extent;
            vkCmdCopyBufferToImage(cmd, staging.handle(), dst_image.handle(),
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

            image_barrier(cmd, {
                .image = dst_image.handle(),
                .old_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .new_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                .src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT,
                .src_access = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dst_stage = final_stage,
                .dst_access = VK_ACCESS_SHADER_READ_BIT,
                .subresource_range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }
            });
        });
    }

    template<class ViewT>
    [[nodiscard]] inline std::size_t view_count(const ViewT& v) noexcept {
        std::size_t n = 0;
        v.each([&](auto&...) { ++n; });
        return n;
    }

    inline bool same_slice(const ave0::BufferSlice& a, const ave0::BufferSlice& b) noexcept {
        return a.buffer == b.buffer && a.offset == b.offset && a.size == b.size;
    }

    template<class T>
    [[nodiscard]] inline std::string to_json_str(const T& value) {
        auto doc = alib0::to_data(value);
        auto out_io = alib0::IOContext::from_memory(std::pmr::vector<std::byte>{});
        (void)doc.dump(out_io, alib0::data::JSON{});
        auto bytes = out_io.get();
        if (!bytes) return {};
        return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    }

} // namespace fog_bridge
