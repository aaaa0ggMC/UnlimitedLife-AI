#pragma once

#include <ave0/error.h>
#include <ave0/render/device.h>

#include <vulkan/vulkan.h>

namespace ave0 {

    struct SamplerCreateInfo {
        VkFilter mag_filter { VK_FILTER_LINEAR };
        VkFilter min_filter { VK_FILTER_LINEAR };
        VkSamplerMipmapMode mipmap_mode { VK_SAMPLER_MIPMAP_MODE_LINEAR };
        VkSamplerAddressMode address_u { VK_SAMPLER_ADDRESS_MODE_REPEAT };
        VkSamplerAddressMode address_v { VK_SAMPLER_ADDRESS_MODE_REPEAT };
        VkSamplerAddressMode address_w { VK_SAMPLER_ADDRESS_MODE_REPEAT };
        bool anisotropy_enable { false };
        f32 max_anisotropy { 1.0f };
        f32 min_lod { 0.0f };
        f32 max_lod { VK_LOD_CLAMP_NONE };
        f32 mip_lod_bias { 0.0f };
        bool compare_enable { false };
        VkCompareOp compare_op { VK_COMPARE_OP_ALWAYS };
        VkBorderColor border_color { VK_BORDER_COLOR_INT_OPAQUE_BLACK };
        bool unnormalized_coordinates { false };
    };

    /// Vulkan VkSampler RAII 封装
    class Sampler {
    public:
        Sampler() noexcept = default;
        ~Sampler() { destroy(); }

        Sampler(const Sampler&) = delete;
        Sampler& operator=(const Sampler&) = delete;

        Sampler(Sampler&& other) noexcept;
        Sampler& operator=(Sampler&& other) noexcept;

        bool create(const Device& device, const SamplerCreateInfo& info = {}, Reporter rep = Reporter::silent());
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkSampler handle() const noexcept { return m_handle; }

    private:
        const Device* m_device { nullptr };
        VkSampler m_handle { VK_NULL_HANDLE };
    };

} // namespace ave0
