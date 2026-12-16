#pragma once

#include <ave0/error.h>
#include <ave0/render/instance.h>
#include <ave0/render/physical_device.h>

#include <vulkan/vulkan.h>

#include <memory>
#include <string>
#include <vector>

struct VmaAllocator_T;

namespace ave0 {

    using VmaAllocatorHandle = VmaAllocator_T*;

    enum class DynamicRenderingMode : u8 {
        Auto = 0,         ///< 优先 Vulkan 1.3 核心 / VK_KHR_dynamic_rendering，不支持则回退 Legacy
        ForceDynamic = 1, ///< 强制要求 Dynamic Rendering
        ForceLegacy  = 2  ///< 强制使用传统 VkRenderPass + VkFramebuffer
    };

    struct DeviceCreateInfo {
        std::vector<std::string> extensions {};
        VkPhysicalDeviceFeatures enabled_features {};
        DynamicRenderingMode rendering_mode { DynamicRenderingMode::Auto };
        bool enable_vma { true };
        const void* p_next { nullptr };
    };

    namespace internal {
        VmaAllocatorHandle create_vma_allocator(
            const Instance& instance,
            const PhysicalDevice& physical_device,
            VkDevice device,
            Reporter rep
        );
        void destroy_vma_allocator(VmaAllocatorHandle allocator) noexcept;
    } // namespace internal

    /// VkDevice + VmaAllocator 共享生命周期控制块：
    /// 持有 InstanceState shared_ptr（声明在最前，析构时最后释放），并被所有子资源通过 shared_ptr 持有，
    /// 保证销毁顺序严格遵循：子资源 -> VmaAllocator -> VkDevice -> VkInstance。
    struct DeviceState {
        std::shared_ptr<InstanceState> instance {};
        VkDevice                       handle { VK_NULL_HANDLE };
        VmaAllocatorHandle             vma { nullptr };
        const VkAllocationCallbacks*   allocator { nullptr };

        DeviceState() noexcept = default;
        DeviceState(std::shared_ptr<InstanceState> inst, VkDevice h, const VkAllocationCallbacks* alloc) noexcept
            : instance(std::move(inst)), handle(h), allocator(alloc) {}
        DeviceState(const DeviceState&) = delete;
        DeviceState& operator=(const DeviceState&) = delete;

        ~DeviceState() noexcept {
            if (handle != VK_NULL_HANDLE) {
                vkDeviceWaitIdle(handle);
            }
            if (vma != nullptr) {
                internal::destroy_vma_allocator(vma);
                vma = nullptr;
            }
            if (handle != VK_NULL_HANDLE) {
                vkDestroyDevice(handle, allocator);
                handle = VK_NULL_HANDLE;
            }
        }
    };

    /// Vulkan 逻辑设备 + VMA 分配器 + 队列与 Dynamic Rendering 函数指针 RAII 封装
    class Device {
    public:
        Device() noexcept = default;
        ~Device() { destroy(); }

        Device(const Device&) = delete;
        Device& operator=(const Device&) = delete;

        Device(Device&& other) noexcept;
        Device& operator=(Device&& other) noexcept;

        bool create(
            const Instance& instance,
            const PhysicalDevice& physical_device,
            const DeviceCreateInfo& info = {},
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        VkResult wait_idle() const noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_state && m_state->handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkDevice handle() const noexcept { return m_state ? m_state->handle : VK_NULL_HANDLE; }
        [[nodiscard]] inline const std::shared_ptr<DeviceState>& shared_state() const noexcept { return m_state; }
        [[nodiscard]] inline const Instance* instance() const noexcept { return m_instance; }
        [[nodiscard]] inline const PhysicalDevice& physical_device() const noexcept { return m_physical; }
        [[nodiscard]] inline VmaAllocatorHandle vma_allocator() const noexcept { return m_state ? m_state->vma : nullptr; }
        [[nodiscard]] inline const QueueFamilyIndices& queue_families() const noexcept { return m_physical.info().indices; }

        [[nodiscard]] inline VkQueue graphics_queue() const noexcept { return m_graphics_queue; }
        [[nodiscard]] inline VkQueue present_queue()  const noexcept { return m_present_queue; }
        [[nodiscard]] inline VkQueue compute_queue()  const noexcept { return m_compute_queue; }
        [[nodiscard]] inline VkQueue transfer_queue() const noexcept { return m_transfer_queue; }

        [[nodiscard]] inline bool using_dynamic_rendering() const noexcept { return m_using_dynamic_rendering; }
        [[nodiscard]] inline const VkPhysicalDeviceLimits& limits() const noexcept { return m_physical.info().properties.limits; }

        [[nodiscard]] inline bool supports_format(FormatField format, FormatFeatureField required) const noexcept {
            if (!m_physical.valid()) return false;
            VkFormatProperties props {};
            vkGetPhysicalDeviceFormatProperties(m_physical.handle(), format, &props);
            return (props.optimalTilingFeatures & required.vk()) == required.vk();
        }

        [[nodiscard]] inline bool queue_family_supports(u32 family, QueueFlagField flags) const noexcept {
            if (!m_physical.valid()) return false;
            const auto& qfs = m_physical.info().queue_families;
            return family < qfs.size() && qfs[family].queueCount > 0 &&
                   (qfs[family].queueFlags & flags.vk()) == flags.vk();
        }

        [[nodiscard]] inline u32 timestamp_valid_bits(u32 family) const noexcept {
            if (!m_physical.valid()) return 0;
            const auto& qfs = m_physical.info().queue_families;
            return family < qfs.size() ? qfs[family].timestampValidBits : 0;
        }

        void cmd_begin_rendering(VkCommandBuffer cmd, const VkRenderingInfo& info) const noexcept;
        void cmd_end_rendering(VkCommandBuffer cmd) const noexcept;

    private:
        const Instance* m_instance { nullptr };
        PhysicalDevice m_physical {};
        std::shared_ptr<DeviceState> m_state {};

        VkQueue m_graphics_queue { VK_NULL_HANDLE };
        VkQueue m_present_queue  { VK_NULL_HANDLE };
        VkQueue m_compute_queue  { VK_NULL_HANDLE };
        VkQueue m_transfer_queue { VK_NULL_HANDLE };

        bool m_using_dynamic_rendering { false };
        PFN_vkCmdBeginRenderingKHR m_fn_begin_rendering { nullptr };
        PFN_vkCmdEndRenderingKHR   m_fn_end_rendering   { nullptr };
    };

} // namespace ave0
