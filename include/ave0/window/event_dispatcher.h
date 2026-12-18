#pragma once

#include <ave0/window/event.h>

#include <algorithm>
#include <array>
#include <functional>
#include <utility>
#include <vector>

namespace ave0 {

    /// 可组合的类型安全窗口事件分发器（供 `WindowBase`、`aui0::render::WindowBinding`、子窗口与上层引擎共用）。
    /// 支持回调内安全增删监听器（拷贝快照分发）与 `ev.handled` 截断。
    class EventDispatcher {
    public:
        template<WindowEvent EventT, class Fn>
        inline ListenerId on(Fn&& cb) {
            const ListenerId id = ++m_next_listener_id;
            const auto idx = static_cast<usize>(EventT::type);
            m_listeners[idx].push_back(ListenerEntry {
                .id = id,
                .fn = [f = std::forward<Fn>(cb)](void* ev_ptr) {
                    f(*static_cast<EventT*>(ev_ptr));
                }
            });
            return id;
        }

        inline bool delete_listener(ListenerId id) noexcept {
            if (id == 0) return false;
            for (auto& bucket : m_listeners) {
                const auto it = std::find_if(bucket.begin(), bucket.end(),
                    [id](const ListenerEntry& e) { return e.id == id; });
                if (it != bucket.end()) {
                    bucket.erase(it);
                    return true;
                }
            }
            return false;
        }

        inline bool off(ListenerId id) noexcept { return delete_listener(id); }

        template<WindowEvent EventT>
        [[nodiscard]] inline bool has_listener() const noexcept {
            return !m_listeners[static_cast<usize>(EventT::type)].empty();
        }

        template<WindowEvent EventT>
        [[nodiscard]] inline usize listener_count() const noexcept {
            return m_listeners[static_cast<usize>(EventT::type)].size();
        }

        template<WindowEvent EventT>
        inline void dispatch(EventT& ev) const {
            const auto& bucket = m_listeners[static_cast<usize>(EventT::type)];
            if (bucket.empty()) return;
            const auto snapshot = bucket;
            for (const auto& entry : snapshot) {
                if (entry.fn) entry.fn(&ev);
                if (ev.handled) break;
            }
        }

        inline void clear() noexcept {
            for (auto& bucket : m_listeners) bucket.clear();
        }

    private:
        struct ListenerEntry {
            ListenerId id { 0 };
            std::function<void(void*)> fn {};
        };

        ListenerId m_next_listener_id { 0 };
        std::array<std::vector<ListenerEntry>, ave0_event_type_count> m_listeners {};
    };

} // namespace ave0
