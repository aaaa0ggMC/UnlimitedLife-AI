#pragma once

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace age0::internal {

    // Single-threaded dispatch. Mutations invalidate only the next snapshot.
    // In-flight callbacks keep their identity and captures across registration changes.
    template<class Entry>
    class CallbackList {
        using Entries = std::vector<std::shared_ptr<Entry>>;
        Entries entries;
        std::shared_ptr<const Entries> cached;

    public:
        void insert(Entry entry) {
            auto it = std::upper_bound(entries.begin(), entries.end(), entry.order,
                [](auto order, const auto& item) { return order < item->order; });
            entries.insert(it, std::make_shared<Entry>(std::move(entry)));
            cached.reset();
        }

        bool remove(auto id) noexcept {
            auto it = std::find_if(entries.begin(), entries.end(), [id](const auto& item) { return item->id == id; });
            if (it == entries.end()) return false;
            entries.erase(it);
            cached.reset();
            return true;
        }

        void clear() noexcept {
            entries.clear();
            cached.reset();
        }

        [[nodiscard]] std::shared_ptr<const Entries> snapshot() {
            if (entries.empty()) return {};
            if (!cached) cached = std::make_shared<const Entries>(entries);
            return cached;
        }
    };
}
