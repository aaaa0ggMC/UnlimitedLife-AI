#pragma once

#include <ave0/error.h>
#include <alib0/internal/string_hash.h>

#include <vulkan/vulkan.h>

#include <memory_resource>
#include <string>
#include <string_view>
#include <unordered_set>

namespace ave0 {

    /// AVE0 全局上下文：持有 PMR 内存资源、Vulkan 分配器回调与永久驻留字符串池
    class Context {
    public:
        explicit Context(
            VkAllocationCallbacks* vk_allocator = nullptr,
            std::pmr::memory_resource* mem = std::pmr::get_default_resource()
        )
            : m_vk_allocator(vk_allocator)
            , m_mem(mem ? mem : std::pmr::get_default_resource())
            , m_intern_pool(m_mem) {}

        Context(const Context&) = delete;
        Context& operator=(const Context&) = delete;
        Context(Context&&) noexcept = default;
        Context& operator=(Context&&) noexcept = default;

        /// 永久驻留字符串（返回的 string_view 在 Context 存活期内绝不失效）
        [[nodiscard]] inline std::string_view intern(std::string_view sv) {
            if (auto it = m_intern_pool.find(sv); it != m_intern_pool.end()) {
                return std::string_view(*it);
            }
            auto [it, _] = m_intern_pool.emplace(sv);
            return std::string_view(*it);
        }

        [[nodiscard]] inline VkAllocationCallbacks* vk_allocator() const noexcept {
            return m_vk_allocator;
        }

        [[nodiscard]] inline std::pmr::memory_resource* memory_resource() const noexcept {
            return m_mem;
        }

        [[nodiscard]] inline std::size_t interned_count() const noexcept {
            return m_intern_pool.size();
        }

    private:
        VkAllocationCallbacks* m_vk_allocator { nullptr };
        std::pmr::memory_resource* m_mem { std::pmr::get_default_resource() };
        std::pmr::unordered_set<
            std::pmr::string,
            alib0::internal::TransparentStringHash,
            alib0::internal::TransparentStringEqual
        > m_intern_pool;
    };

} // namespace ave0
