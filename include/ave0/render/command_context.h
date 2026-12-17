#pragma once

#include <ave0/reflect/constant.h>
#include <ave0/render/buffer.h>
#include <ave0/render/device.h>
#include <ave0/render/pipeline.h>

#include <vulkan/vulkan.h>

#include <span>

namespace ave0 {

    /// 命令缓冲录制上下文（类型安全 PushConstant 反射写入 + 便捷绘制/派发封装）
    class GraphicsContext {
    public:
        GraphicsContext(const Device& device, VkCommandBuffer cmd) noexcept
            : m_device(&device)
            , m_cmd(cmd) {}

        [[nodiscard]] inline VkCommandBuffer cmd() const noexcept { return m_cmd; }
        [[nodiscard]] inline const Device& device() const noexcept { return *m_device; }

        inline void set_viewport_scissor(VkExtent2D extent) const noexcept {
            VkViewport vp {};
            vp.x        = 0.0f;
            vp.y        = 0.0f;
            vp.width    = static_cast<f32>(extent.width);
            vp.height   = static_cast<f32>(extent.height);
            vp.minDepth = 0.0f;
            vp.maxDepth = 1.0f;
            vkCmdSetViewport(m_cmd, 0, 1, &vp);

            VkRect2D scissor {};
            scissor.offset = { 0, 0 };
            scissor.extent = extent;
            vkCmdSetScissor(m_cmd, 0, 1, &scissor);
        }

        inline void bind_graphics_pipeline(const GraphicsPipeline& pipe) const noexcept {
            vkCmdBindPipeline(m_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe.handle());
        }

        inline void bind_compute_pipeline(const ComputePipeline& pipe) const noexcept {
            vkCmdBindPipeline(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.handle());
        }

        inline void bind_vertex_buffer(const Buffer& buf, u32 binding = 0, VkDeviceSize offset = 0) const noexcept {
            const VkBuffer handle = buf.handle();
            vkCmdBindVertexBuffers(m_cmd, binding, 1, &handle, &offset);
        }

        inline void bind_index_buffer(
            const Buffer& buf,
            VkIndexType type = VK_INDEX_TYPE_UINT32,
            VkDeviceSize offset = 0
        ) const noexcept {
            vkCmdBindIndexBuffer(m_cmd, buf.handle(), offset, type);
        }

        inline void bind_descriptor_sets(
            VkPipelineBindPoint bind_point,
            const PipelineLayout& layout,
            u32 first_set,
            std::span<const VkDescriptorSet> sets,
            std::span<const u32> dynamic_offsets = {}
        ) const noexcept {
            vkCmdBindDescriptorSets(
                m_cmd,
                bind_point,
                layout.handle(),
                first_set,
                static_cast<u32>(sets.size()),
                sets.data(),
                static_cast<u32>(dynamic_offsets.size()),
                dynamic_offsets.empty() ? nullptr : dynamic_offsets.data()
            );
        }

        /// 编译期反射单字段 PushConstant 写入：ctx.push_constant<&MyPC::mvp>(layout, stages, mat)
        template<auto MemberPtr, class FieldT>
        inline void push_constant(
            const PipelineLayout& layout,
            VkShaderStageFlags stages,
            const FieldT& value
        ) const noexcept {
            constexpr auto info = get_member_info<MemberPtr>();
            static_assert(sizeof(FieldT) == info.size, "push_constant value size must match member size");
            vkCmdPushConstants(m_cmd, layout.handle(), stages, info.offset, info.size, &value);
        }

        /// 整结构体 PushConstant 写入
        template<class StructT>
        inline void push_constants(
            const PipelineLayout& layout,
            VkShaderStageFlags stages,
            const StructT& value,
            u32 offset = 0
        ) const noexcept {
            vkCmdPushConstants(m_cmd, layout.handle(), stages, offset, static_cast<u32>(sizeof(StructT)), &value);
        }

        inline void draw(u32 vertex_count, u32 instance_count = 1, u32 first_vertex = 0, u32 first_instance = 0) const noexcept {
            vkCmdDraw(m_cmd, vertex_count, instance_count, first_vertex, first_instance);
        }

        inline void draw_indexed(u32 index_count, u32 instance_count = 1, u32 first_index = 0, i32 vertex_offset = 0, u32 first_instance = 0) const noexcept {
            vkCmdDrawIndexed(m_cmd, index_count, instance_count, first_index, vertex_offset, first_instance);
        }

        inline void dispatch(u32 group_x, u32 group_y = 1, u32 group_z = 1) const noexcept {
            vkCmdDispatch(m_cmd, group_x, group_y, group_z);
        }

    private:
        const Device* m_device { nullptr };
        VkCommandBuffer m_cmd { VK_NULL_HANDLE };
    };

} // namespace ave0
