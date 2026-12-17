#pragma once

#include <age0/types.h>
#include <age0/error.h>
#include <alib0/storage/slot_pool.h>
#include <alib0/storage/string_hash.h>
#include <atomic>
#include <memory>
#include <unordered_map>

namespace age0::internal {

    // 低 24 位为槽位，高 40 位是同类型所有 Context 共享的发布序号。
    // 由 Context 的 resource_mutex 保护。只在最后一步发布完整、不可变的资源。
    template<class Id, class T>
    class ResourceTable {
        using Ptr = std::shared_ptr<const T>;
        struct Slot {
            Id id {};
            Ptr object;
            void cleanup() noexcept { object.reset(); }
        };
        alib0::SlotPool<Slot, {.use_freelist = false}> slots;
        std::unordered_map<std::string, Id, alib0::TransparentStringHash, alib0::TransparentStringEqual> names;
        static inline std::atomic<u64> sequence { 1 };

        static usize index(Id id) noexcept { return static_cast<u64>(id) & 0xffffffu; }

    public:
        Id find(std::string_view name) const noexcept {
            const auto it = names.find(name);
            return it == names.end() ? Id{} : it->second;
        }

        Ptr get(Id id) const noexcept {
            const usize i = index(id);
            return slots.is_occupied(i) && slots[i].id == id ? slots[i].object : nullptr;
        }

        Id publish(T data, NameConflictPolicy policy, Reporter rep, Id replace = {}) {
            if (replace != Id{}) {
                auto old = get(replace);
                if (!old) {
                    rep.report(ErrorAge::InvalidArgument, "Cannot reload an expired resource");
                    return {};
                }
                data.name = old->name;
                slots[index(replace)].object = std::make_shared<T>(std::move(data));
                return replace;
            }
            if (auto existing = find(data.name); existing != Id{}) {
                if (policy == NameConflictPolicy::ReuseExisting) return existing;
                if (policy == NameConflictPolicy::Error) {
                    rep.report(ErrorAge::AlreadyCreated, "Resource '{}' already registered", data.name);
                    return {};
                }
                const auto base = data.name;
                u64 suffix = 2;
                do { data.name = base + "#" + std::to_string(suffix++); } while (find(data.name) != Id{});
            }
            const auto generation = sequence.fetch_add(1, std::memory_order_relaxed);
            if (generation >= (u64{1} << 40) || (!slots.free_count() && slots.size() >= (1u << 24))) {
                rep.report(ErrorAge::InvalidArgument, "Resource table exhausted");
                return {};
            }
            auto object = std::make_shared<T>(std::move(data));
            auto [i, slot] = slots.acquire(Slot{});
            const auto id = static_cast<Id>((generation << 24) | i);
            try {
                if (!object->name.empty()) names.emplace(object->name, id);
            } catch (...) {
                slots.release(i);
                throw;
            }
            slot = {id, std::move(object)};
            return id;
        }

        bool erase(Id id) noexcept {
            auto object = get(id);
            if (!object) return false;
            if (!object->name.empty()) names.erase(object->name);
            return slots.release(index(id));
        }

        void clear() { names.clear(); slots.clear(); }
    };

}
