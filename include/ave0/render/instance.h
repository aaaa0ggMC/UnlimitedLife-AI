#pragma once

#include <ave0/context.h>
#include <ave0/core/vk_info.h>
#include <ave0/error.h>

#include <vulkan/vulkan.h>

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

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkInstance handle() const noexcept { return m_handle; }
        [[nodiscard]] inline Context* context() const noexcept { return m_ctx; }
        [[nodiscard]] inline ApiVersion api_version() const noexcept { return m_api_version; }
        [[nodiscard]] inline const std::vector<std::string>& enabled_extensions() const noexcept { return m_extensions; }
        [[nodiscard]] inline const std::vector<std::string>& enabled_layers() const noexcept { return m_layers; }

    private:
        Context* m_ctx { nullptr };
        VkInstance m_handle { VK_NULL_HANDLE };
        ApiVersion m_api_version { ave0_vk_1_0 };
        std::vector<std::string> m_extensions {};
        std::vector<std::string> m_layers {};
    };

} // namespace ave0
