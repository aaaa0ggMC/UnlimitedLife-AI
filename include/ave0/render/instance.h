#pragma once

#include <ave0/context.h>
#include <ave0/core/vk_info.h>
#include <ave0/error.h>

#include <vulkan/vulkan.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ave0 {

    struct InstanceCreateInfo {
        Context* ctx { nullptr };
        std::string app_name { "AVE0 App" };
        Version app_version { 1, 0, 0 };
        std::string engine_name { "AVE0" };
        Version engine_version { 1, 0, 0 };
        ApiVersion api_version { ave0_vk_1_3 };
        std::vector<std::string> extensions {};
        std::vector<std::string> layers {};
        const void* p_next { nullptr };
        VkInstanceCreateFlags flags { 0 };
    };

    /// VkInstance 共享生命周期控制块：由所有子对象（Device / Surface / DebugMessenger）通过 shared_ptr 持有，
    /// 保证 VkInstance 永远在最后一个依赖子对象销毁后才调用 vkDestroyInstance。
    struct InstanceState {
        VkInstance                   handle { VK_NULL_HANDLE };
        const VkAllocationCallbacks* allocator { nullptr };

        InstanceState() noexcept = default;
        InstanceState(VkInstance h, const VkAllocationCallbacks* alloc) noexcept
            : handle(h), allocator(alloc) {}
        InstanceState(const InstanceState&) = delete;
        InstanceState& operator=(const InstanceState&) = delete;

        ~InstanceState() noexcept {
            if (handle != VK_NULL_HANDLE) {
                vkDestroyInstance(handle, allocator);
                handle = VK_NULL_HANDLE;
            }
        }
    };

    /// Vulkan VkInstance RAII 封装（支持枚举实例扩展/校验层与最高 API 版本）
    class Instance {
    public:
        Instance() noexcept = default;
        ~Instance() { destroy(); }

        Instance(const Instance&) = delete;
        Instance& operator=(const Instance&) = delete;

        Instance(Instance&& other) noexcept;
        Instance& operator=(Instance&& other) noexcept;

        [[nodiscard]] static ApiVersion query_api_version() noexcept;
        [[nodiscard]] static std::vector<ExtensionProperties> enumerate_extensions(
            const char* layer_name = nullptr,
            Reporter rep = Reporter::silent()
        );
        [[nodiscard]] static std::vector<LayerProperties> enumerate_layers(
            Reporter rep = Reporter::silent()
        );

        bool create(const InstanceCreateInfo& info, Reporter rep = Reporter::silent());
        void destroy() noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_state && m_state->handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkInstance handle() const noexcept { return m_state ? m_state->handle : VK_NULL_HANDLE; }
        [[nodiscard]] inline const std::shared_ptr<InstanceState>& shared_state() const noexcept { return m_state; }
        [[nodiscard]] inline Context* context() const noexcept { return m_ctx; }
        [[nodiscard]] inline ApiVersion api_version() const noexcept { return m_api_version; }
        [[nodiscard]] inline const std::vector<std::string>& enabled_extensions() const noexcept { return m_extensions; }
        [[nodiscard]] inline const std::vector<std::string>& enabled_layers() const noexcept { return m_layers; }

    private:
        Context* m_ctx { nullptr };
        std::shared_ptr<InstanceState> m_state {};
        ApiVersion m_api_version { ave0_vk_1_0 };
        std::vector<std::string> m_extensions {};
        std::vector<std::string> m_layers {};
    };

} // namespace ave0
