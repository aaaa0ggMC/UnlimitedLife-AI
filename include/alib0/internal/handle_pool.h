#pragma once

#include <alib0/storage/slot_pool.h>

#include <cstdint>
#include <optional>
#include <stdexcept>

namespace alib0::internal {

    /// 仅在原池中有效。调用方负责同步，借用的指针不可跨越池的修改。
    template<class T>
    struct Handle {
        std::uint64_t value {};
        [[nodiscard]] std::uint32_t index() const noexcept { return static_cast<std::uint32_t>(value); }
        [[nodiscard]] std::uint32_t generation() const noexcept { return value >> 32; }
        bool operator==(const Handle&) const = default;
    };

    /// 位图复用槽位，释放时立即析构 T。clear 保留代际，代际耗尽的槽位永久退役。
    template<class T>
    class HandlePool {
        static_assert(std::is_nothrow_move_constructible_v<T> || std::is_copy_constructible_v<T>);

        struct Entry {
            std::uint32_t generation = 1;
            std::optional<T> item;

            explicit Entry(T&& value) : item(std::in_place, std::move(value)) {}
            void reset(T&& value) { item.emplace(std::move(value)); }

            Handle<T> handle(std::size_t index) const noexcept {
                return {(std::uint64_t{generation} << 32) | index};
            }
        };

        // release 不需要扩容空闲索引栈，可用于 noexcept 析构路径。
        SlotPool<Entry, {.use_freelist = false}> slots;
        std::size_t retired = 0;

    public:
        HandlePool() = default;
        HandlePool(const HandlePool&) = delete;
        HandlePool& operator=(const HandlePool&) = delete;

        [[nodiscard]] std::size_t size() const noexcept { return slots.occupied_count() - retired; }

        [[nodiscard]] Handle<T> insert(T value) {
            if (slots.free_count() == 0 && slots.size() >= UINT32_MAX)
                throw std::length_error("HandlePool index exhausted");
            auto [index, entry] = slots.acquire(std::move(value));
            return entry.handle(index);
        }

        [[nodiscard]] const T* get(Handle<T> id) const noexcept {
            if (!slots.is_occupied(id.index())) return nullptr;
            const auto& entry = slots[id.index()];
            return entry.generation == id.generation() && entry.item ? &*entry.item : nullptr;
        }

        [[nodiscard]] T* get(Handle<T> id) noexcept {
            return const_cast<T*>(std::as_const(*this).get(id));
        }

        bool erase(Handle<T> id) noexcept {
            if (!get(id)) return false;
            auto& entry = slots[id.index()];
            entry.item.reset();
            if (entry.generation == UINT32_MAX) {
                ++retired;
            } else {
                ++entry.generation;
                slots.release(id.index());
            }
            return true;
        }

        /// 遍历期间只允许删除当前项。
        template<class Fn>
        void for_each(Fn&& fn) {
            slots.for_each([&](std::size_t index, Entry& entry) {
                if (entry.item) fn(entry.handle(index), *entry.item);
            });
        }

        void clear() noexcept {
            for_each([this](Handle<T> id, T&) { erase(id); });
        }
    };

}
