#pragma once

#include <alib0/error.h>
#include <alib0/io.h>
#include <alib0/lua.h>
#include <aui0/ui.h>

#include <initializer_list>
#include <memory>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

namespace aui0::lua {

    /// 临时借用式具名可调用描述符（仅用于 `Bridge::register_library` 当场同步绑定，严禁跨语句保存）。
    /// 运行时零额外间接调用：绑定时直接将原始可调用对象转发给 `alib0::lua::Table::set_function`。
    struct LuaFn {
        std::string_view name {};
        void (*bind)(alib0::lua::Table&, std::string_view, void*, alib0::Reporter) { nullptr };
        void* ptr { nullptr };

        template<class Fn>
            requires (!std::same_as<std::remove_cvref_t<Fn>, LuaFn>)
        LuaFn(std::string_view n, Fn&& f) noexcept
            : name(n)
            , bind([](alib0::lua::Table& t, std::string_view k, void* p, alib0::Reporter r) {
                  t.set_function(k, std::forward<Fn>(*static_cast<std::remove_reference_t<Fn>*>(p)), r);
              })
            , ptr(const_cast<void*>(static_cast<const void*>(&f))) {}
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
        /// 支持直接写 `register_library("admin", { {"toggle", fn1}, {"go", fn2} })`。
        inline bool register_library(std::string_view lib, std::initializer_list<LuaFn> entries,
                                     alib0::Reporter rep = alib0::Reporter::silent()) {
            auto* st = state();
            if (!st) return false;
            auto target = lib.empty() ? st->globals() : st->create_table(0, static_cast<int>(entries.size()));
            for (const auto& entry : entries) {
                if (entry.bind) entry.bind(target, entry.name, entry.ptr, rep);
            }
            if (!lib.empty()) st->set(lib, target, rep);
            return true;
        }

        /// 设置 Lua 运行时回调（如内联 `on-click` 执行失败）的错误上报目标。
        void set_reporter(alib0::Reporter rep) noexcept;

    private:
        std::optional<alib0::lua::Table> ensure_node_table(std::string_view id, alib0::Reporter rep);

        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };

} // namespace aui0::lua
