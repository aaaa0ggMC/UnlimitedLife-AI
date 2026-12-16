#pragma once

#include <ave0/error.h>
#include <ave0/render/device.h>

#include <vulkan/vulkan.h>

#include <span>
#include <vector>

namespace ave0 {

    /// Vulkan GPU 时间戳/统计查询池 RAII 封装
    class QueryPool {
    public:
        QueryPool() noexcept = default;
        ~QueryPool() { destroy(); }

        QueryPool(const QueryPool&) = delete;
        QueryPool& operator=(const QueryPool&) = delete;

        QueryPool(QueryPool&& other) noexcept;
        QueryPool& operator=(QueryPool&& other) noexcept;

        bool create(
            const Device& device,
            u32 query_count,
            VkQueryType query_type = VK_QUERY_TYPE_TIMESTAMP,
            Reporter rep = Reporter::silent()
        );
        void destroy() noexcept;

        void cmd_reset(VkCommandBuffer cmd, u32 first_query = 0, u32 count = 0) const noexcept;
        void cmd_write_timestamp(
            VkCommandBuffer cmd,
            VkPipelineStageFlagBits stage,
            u32 query_index
        ) const noexcept;

        [[nodiscard]] std::vector<u64> get_results(
            u32 first_query = 0,
            u32 count = 0,
            Reporter rep = Reporter::silent()
        ) const;

        /// 非阻塞查询结果（不带 WAIT_BIT，未就绪时返回 false，避免首帧死锁）
        [[nodiscard]] bool try_get_results(
            std::span<u64> out,
            u32 first_query = 0
        ) const noexcept;

        [[nodiscard]] inline bool valid() const noexcept { return m_handle != VK_NULL_HANDLE; }
        [[nodiscard]] inline VkQueryPool handle() const noexcept { return m_handle; }
        [[nodiscard]] inline u32 count() const noexcept { return m_count; }

    private:
        const Device* m_device { nullptr };
        std::shared_ptr<DeviceState> m_device_state {};
        VkQueryPool m_handle { VK_NULL_HANDLE };
        u32 m_count { 0 };
    };

} // namespace ave0
