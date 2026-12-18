#pragma once

#include <alib0/error.h>
#include <alib0/io.h>
#include <alib0/lua.h>
#include <aui0/ui.h>

#include <concepts>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace aui0::lua {

    /// 具名可调用二元组约束（如 `std::pair{"fn", lambda}`），用于 `Bridge::register_library`。
    template<class P>
    concept NamedFn = requires {
        typename std::tuple_size<std::remove_cvref_t<P>>::type;
        requires std::tuple_size_v<std::remove_cvref_t<P>> == 2;
    } && requires(P&& p) {
        { std::get<0>(p) } -> std::convertible_to<std::string_view>;
        std::get<1>(p);
    };

    /// `aui0` 的独立轻量 Lua 脚本桥接层（基于 `alib0::lua` C++26 `<meta>`，零 sol2、零虚函数，不污染 `aui0` 核心）。
    /// 绑定后在 Lua 全局暴露 `ui` 表（`set_var/var/set_text/set_class/set_visible/set_theme/theme/on/watch/animate`），
    /// 并在 `ui::Context` 注册 `:Script` DSL 标签（支持 `alib0::dsl` 三引号/单引号原始块字符串）。
    class Bridge {
    public:
        Bridge();
        ~Bridge() noexcept;
        Bridge(Bridge&&) noexcept;
        Bridge& operator=(Bridge&&) noexcept;

        Bridge(const Bridge&) = delete;
        Bridge& operator=(const Bridge&) = delete;

        /// 绑定 ui::Context（ctx 须比 Bridge 长寿）。external_state 为空时内部自建 State。
        bool attach(ui::Context& ctx, alib0::lua::State* external_state = nullptr,
                    alib0::Reporter rep = alib0::Reporter::silent());
        void detach() noexcept;

        /// 执行 Lua 脚本源码或 IOContext；错误经 rep 上报。
        bool exec(std::string_view code, std::string_view chunk_name = "aui.lua",
                  alib0::Reporter rep = alib0::Reporter::silent());
        bool exec(alib0::IOContext& io, std::string_view chunk_name = "aui.lua",
                  alib0::Reporter rep = alib0::Reporter::silent());
        bool exec(alib0::IOContext&& io, std::string_view chunk_name = "aui.lua",
                  alib0::Reporter rep = alib0::Reporter::silent()) {
            return exec(io, chunk_name, rep);
        }

        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] alib0::lua::State* state() noexcept;

        /// 将任意 C++ 函数/lambda 注册为 Lua 全局函数，供 `.aui` 的 `:Script` 或内联 `on-click='fn()'` 调用。
        template<class Fn>
        bool register_fn(std::string_view name, Fn&& fn, alib0::Reporter rep = alib0::Reporter::silent()) {
            auto* st = state();
            if (!st) return false;
            st->set_function(name, std::forward<Fn>(fn), rep);
            return true;
        }

        /// 为指定 `id` 的 UI 节点暴露专属方法，在 `.aui` 的内联 `on-click='self.save()'` 中直接调用。
        template<class Fn>
        bool register_on(std::string_view id, std::string_view method, Fn&& fn,
                         alib0::Reporter rep = alib0::Reporter::silent()) {
            auto tbl = ensure_node_table(id, rep);
            if (!tbl) return false;
            tbl->set_function(method, std::forward<Fn>(fn), rep);
            return true;
        }

        /// 批量注册一组具名 C++ 函数到 Lua 表 `lib`（`lib` 为空串 `""` 时直接注册到全局表）。
        template<NamedFn... Entries>
        bool register_library(std::string_view lib, std::tuple<Entries...> entries,
                              alib0::Reporter rep = alib0::Reporter::silent()) {
            auto* st = state();
            if (!st) return false;
            auto target = lib.empty() ? st->globals() : st->create_table(0, sizeof...(Entries));
            std::apply([&](auto&&... entry) {
                (target.set_function(std::string_view(std::get<0>(entry)),
                                     std::forward<decltype(std::get<1>(entry))>(std::get<1>(entry)), rep), ...);
            }, std::move(entries));
            if (!lib.empty()) st->set(lib, target, rep);
            return true;
        }

        /// 变参便捷重载：可直接写 `register_library("admin", std::pair{"a", fn1}, std::pair{"b", fn2})`。
        template<NamedFn... Entries>
            requires (sizeof...(Entries) > 0)
        bool register_library(std::string_view lib, Entries&&... entries) {
            return register_library(lib, std::forward_as_tuple(std::forward<Entries>(entries)...));
        }

        /// 设置 Lua 运行时回调（如内联 `on-click` 执行失败）的错误上报目标。
        void set_reporter(alib0::Reporter rep) noexcept;

    private:
        std::optional<alib0::lua::Table> ensure_node_table(std::string_view id, alib0::Reporter rep);

        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };

} // namespace aui0::lua
