#pragma once

#include <ave0/error.h>
#include <ave0/render/device.h>

#include <vulkan/vulkan.h>

namespace ave0 {

    struct SamplerCreateInfo {
        FilterField mag_filter { Filter::Linear };
        FilterField min_filter { Filter::Linear };
        MipmapModeField mipmap_mode { SamplerMipmapMode::Linear };
        AddressModeField address_u { AddressMode::Repeat };
        AddressModeField address_v { AddressMode::Repeat };
        AddressModeField address_w { AddressMode::Repeat };
        bool anisotropy_enable { false };
        f32 max_anisotropy { 1.0f };
        f32 min_lod { 0.0f };
        f32 max_lod { VK_LOD_CLAMP_NONE };
        f32 mip_lod_bias { 0.0f };
        bool compare_enable { false };
        CompareOpField compare_op { CompareOp::Always };
        BorderColorField border_color { BorderColor::IntOpaqueBlack };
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
        std::shared_ptr<DeviceState> m_device_state {};
        VkSampler m_handle { VK_NULL_HANDLE };
    };

} // namespace ave0
