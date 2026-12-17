#pragma once

#include <ave0/error.h>

#include <vulkan/vulkan.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <optional>
#include <span>

namespace ave0 {

    /// 指向某块 VkBuffer 子区间的轻量视图（零所有权）
    struct BufferSlice {
        VkBuffer buffer { VK_NULL_HANDLE };
        VkDeviceSize offset { 0 };
        VkDeviceSize size { 0 };

        [[nodiscard]] inline constexpr bool valid() const noexcept {
            return buffer != VK_NULL_HANDLE && size > 0;
        }

        [[nodiscard]] inline constexpr VkDescriptorBufferInfo descriptor_info() const noexcept {
            return VkDescriptorBufferInfo { buffer, offset, size };
        }

        [[nodiscard]] inline constexpr bool same_region(const BufferSlice& other) const noexcept {
            return buffer == other.buffer && offset == other.offset && size == other.size;
        }

        [[nodiscard]] inline constexpr bool operator==(const BufferSlice&) const noexcept = default;
    };

    /// 指向持久映射 VkBuffer 子区间的轻量视图（同时携带 GPU BufferSlice 与 CPU 映射指针，支持 .as<T>()）
    struct MappedSlice {
        BufferSlice gpu {};
        void*       cpu { nullptr };

        [[nodiscard]] inline constexpr bool valid() const noexcept {
            return gpu.valid() && cpu != nullptr;
        }

        template<class T>
        [[nodiscard]] inline std::span<T> as() const noexcept {
            if (!valid() || sizeof(T) == 0) return {};
            const std::size_t count = static_cast<std::size_t>(gpu.size) / sizeof(T);
            return std::span<T>(static_cast<T*>(cpu), count);
        }

        template<class T>
        [[nodiscard]] inline std::span<T> as(std::size_t count) const noexcept {
            auto full = as<T>();
            return full.first(std::min(count, full.size()));
        }
    };

    /// 向上对齐至 alignment（要求 alignment 为 2 的幂；否则回退通用整除对齐）
    [[nodiscard]] inline constexpr VkDeviceSize align_up(VkDeviceSize value, VkDeviceSize alignment) noexcept {
        if (alignment <= 1) return value;
        if (std::has_single_bit(alignment)) {
            return (value + alignment - 1) & ~(alignment - 1);
        }
        const VkDeviceSize rem = value % alignment;
        return rem == 0 ? value : (value + (alignment - rem));
    }

    /// 线性子缓冲分配器（适用于每帧动态 UBO / Staging Ring Buffer，纯逻辑可独立单测）
    class LinearBufferArena {
    public:
        LinearBufferArena() noexcept = default;
        LinearBufferArena(VkBuffer buffer, VkDeviceSize capacity, VkDeviceSize base_offset = 0) noexcept
            : m_buffer(buffer)
            , m_base_offset(base_offset)
            , m_capacity(capacity) {}

        [[nodiscard]] std::optional<BufferSlice> allocate(
            VkDeviceSize size,
            VkDeviceSize alignment = 16
        ) noexcept {
            if (size == 0 || m_buffer == VK_NULL_HANDLE) return std::nullopt;
            if (m_cursor > UINT64_MAX - m_base_offset) return std::nullopt;
            const auto start = m_base_offset + m_cursor;
            const auto offset = align_up(start, alignment);
            if (offset < start || size > UINT64_MAX - offset) return std::nullopt;
            const auto aligned = offset - m_base_offset;
            if (aligned > m_capacity || size > (m_capacity - aligned)) {
                return std::nullopt;
            }
            m_cursor = aligned + size;
            return BufferSlice {
                .buffer = m_buffer,
                .offset = offset,
                .size   = size
            };
        }

        inline void reset() noexcept { m_cursor = 0; }

        [[nodiscard]] inline VkDeviceSize capacity()  const noexcept { return m_capacity; }
        [[nodiscard]] inline VkDeviceSize used()      const noexcept { return m_cursor; }
        [[nodiscard]] inline VkDeviceSize remaining() const noexcept { return m_capacity - m_cursor; }

    private:
        VkBuffer m_buffer { VK_NULL_HANDLE };
        VkDeviceSize m_base_offset { 0 };
        VkDeviceSize m_capacity { 0 };
        VkDeviceSize m_cursor { 0 };
    };

} // namespace ave0
