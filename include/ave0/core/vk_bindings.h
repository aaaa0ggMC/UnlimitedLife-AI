#pragma once

#include <ave0/error.h>

#include <vulkan/vulkan.h>

#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace ave0 {

    /// 顶点绑定描述包装
    struct VertexBinding {
        u32 binding { 0 };
        u32 stride { 0 };
        VkVertexInputRate input_rate { VK_VERTEX_INPUT_RATE_VERTEX };

        [[nodiscard]] constexpr operator VkVertexInputBindingDescription() const noexcept {
            return VkVertexInputBindingDescription {
                .binding = binding,
                .stride = stride,
                .inputRate = input_rate
            };
        }
    };

    /// 顶点属性描述包装
    struct VertexAttribute {
        u32 location { 0 };
        u32 binding { 0 };
        VkFormat format { VK_FORMAT_R32G32B32A32_SFLOAT };
        u32 offset { 0 };

        [[nodiscard]] constexpr operator VkVertexInputAttributeDescription() const noexcept {
            return VkVertexInputAttributeDescription {
                .location = location,
                .binding = binding,
                .format = format,
                .offset = offset
            };
        }
    };

    /// Push Constant 成员属性描述
    struct ConstantAttribute {
        std::string name {};
        u32 offset { 0 };
        u32 size { 0 };
        VkShaderStageFlags stage_flags { VK_SHADER_STAGE_ALL_GRAPHICS };

        [[nodiscard]] constexpr operator VkPushConstantRange() const noexcept {
            return VkPushConstantRange {
                .stageFlags = stage_flags,
                .offset = offset,
                .size = size
            };
        }
    };

    /// 描述符布局绑定描述（附带 UBO / SSBO / Sampler 工厂方法）
    struct DescriptorBinding {
        u32 binding { 0 };
        VkDescriptorType descriptor_type { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER };
        u32 descriptor_count { 1 };
        VkShaderStageFlags stage_flags { VK_SHADER_STAGE_ALL_GRAPHICS };
        const VkSampler* immutable_samplers { nullptr };
        VkDescriptorBindingFlags binding_flags { 0 };

        [[nodiscard]] constexpr operator VkDescriptorSetLayoutBinding() const noexcept {
            return VkDescriptorSetLayoutBinding {
                .binding = binding,
                .descriptorType = descriptor_type,
                .descriptorCount = descriptor_count,
                .stageFlags = stage_flags,
                .pImmutableSamplers = immutable_samplers
            };
        }

        [[nodiscard]] static constexpr DescriptorBinding ubo(
            u32 b,
            VkShaderStageFlags stages = VK_SHADER_STAGE_ALL_GRAPHICS,
            u32 count = 1,
            VkDescriptorBindingFlags flags = 0
        ) noexcept {
            return DescriptorBinding { b, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count, stages, nullptr, flags };
        }

        [[nodiscard]] static constexpr DescriptorBinding dynamic_ubo(
            u32 b,
            VkShaderStageFlags stages = VK_SHADER_STAGE_ALL_GRAPHICS,
            u32 count = 1,
            VkDescriptorBindingFlags flags = 0
        ) noexcept {
            return DescriptorBinding { b, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, count, stages, nullptr, flags };
        }

        [[nodiscard]] static constexpr DescriptorBinding ssbo(
            u32 b,
            VkShaderStageFlags stages = VK_SHADER_STAGE_ALL_GRAPHICS,
            u32 count = 1,
            VkDescriptorBindingFlags flags = 0
        ) noexcept {
            return DescriptorBinding { b, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count, stages, nullptr, flags };
        }

        [[nodiscard]] static constexpr DescriptorBinding dynamic_ssbo(
            u32 b,
            VkShaderStageFlags stages = VK_SHADER_STAGE_ALL_GRAPHICS,
            u32 count = 1,
            VkDescriptorBindingFlags flags = 0
        ) noexcept {
            return DescriptorBinding { b, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, count, stages, nullptr, flags };
        }

        [[nodiscard]] static constexpr DescriptorBinding combined_image_sampler(
            u32 b,
            VkShaderStageFlags stages = VK_SHADER_STAGE_FRAGMENT_BIT,
            u32 count = 1,
            const VkSampler* samplers = nullptr,
            VkDescriptorBindingFlags flags = 0
        ) noexcept {
            return DescriptorBinding { b, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count, stages, samplers, flags };
        }

        [[nodiscard]] static constexpr DescriptorBinding storage_image(
            u32 b,
            VkShaderStageFlags stages = VK_SHADER_STAGE_COMPUTE_BIT,
            u32 count = 1,
            VkDescriptorBindingFlags flags = 0
        ) noexcept {
            return DescriptorBinding { b, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, count, stages, nullptr, flags };
        }
    };

    /// 描述符集布局配置
    struct DescriptorSetLayoutInfo {
        std::vector<DescriptorBinding> bindings {};
        VkDescriptorSetLayoutCreateFlags flags { 0 };
        const void* p_next { nullptr };

        DescriptorSetLayoutInfo() = default;

        DescriptorSetLayoutInfo(
            std::vector<DescriptorBinding> b,
            VkDescriptorSetLayoutCreateFlags f = 0,
            const void* next = nullptr
        )
            : bindings(std::move(b))
            , flags(f)
            , p_next(next) {}

        DescriptorSetLayoutInfo(
            std::initializer_list<DescriptorBinding> b,
            VkDescriptorSetLayoutCreateFlags f = 0,
            const void* next = nullptr
        )
            : bindings(b)
            , flags(f)
            , p_next(next) {}
    };

} // namespace ave0
