#pragma once

#include <alib0/error.h>
#include <alib0/io.h>
#include <alib0/lua.h>
#include <aui0/ui.h>

#include <concepts>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

namespace aui0::lua {

    /// 非拥有、仅借用可调用对象地址的轻量具名视图（仅用于 `Bridge::register_library` 当场同步绑定）。
    /// 运行时零额外间接调用：绑定时直接将原始可调用对象（含 lambda、函数指针、仿函数）转发给
    /// `alib0::lua::Table::set_function`。
    /// @warning `LuaFn` 只保存 `const` 擦除后的原始对象指针 `ptr` 与 `name` 视图，不延长任何临时对象的生命周期。
    ///          **严禁**将 `LuaFn` 或包含它的 `std::initializer_list<LuaFn>` 存入变量、容器、成员变量，
    ///          或跨完整表达式/语句传递，否则在临时 lambda 析构后会产生悬垂指针（未定义行为）。
    struct LuaFn {
        std::string_view name {};
        void (*bind)(alib0::lua::Table&, std::string_view, void*, alib0::Reporter) { nullptr };
        void* ptr { nullptr };

        /// 构造非拥有视图并借用 `f` 的地址（调用方须保证 `f` 存活至 `register_library` 返回）。
        template<class Fn>
            requires (!std::same_as<std::remove_cvref_t<Fn>, LuaFn>)
        LuaFn(std::string_view n, Fn&& f) noexcept
            : name(n)
            , bind([](alib0::lua::Table& t, std::string_view k, void* p, alib0::Reporter r) {
                  t.set_function(k, std::forward<Fn>(*static_cast<std::remove_reference_t<Fn>*>(p)), r);
              })
            , ptr(const_cast<void*>(static_cast<const void*>(&f))) {}
    };

    /// 内置 `ui` 系统库按需开关（默认全部启用，传给 `Bridge::register_system_libraries`）。
    /// @note 仅包含纯 UI / 沙箱内能力，**不提供任何对外 IO**（文件、网络、进程、系统时间等）；
    ///       此类能力须由宿主通过 `Bridge::register_library` / `register_fn` 按需自行注册。
    struct SystemLibraryOptions {
        bool dom { true };       ///< 节点查询、修改与批量挂载：`ui.find/exists/set_text/set_class/has_class/set_visible/mount/replace/clear/remove` 及节点代理对应方法
        bool vars { true };      ///< 响应式变量：`ui.var/set_var/watch`
        bool events { true };    ///< 动作事件订阅：`ui.on`
        bool theme { true };     ///< 样式主题：`ui.theme/set_theme`
        bool animation { true }; ///< 属性动画：`ui.animate` 及 `node:animate`
        bool operator==(const SystemLibraryOptions&) const = default;
    };

    /// `aui0` 的独立轻量 Lua 脚本桥接层（基于 `alib0::lua` C++26 `<meta>`，零 sol2、零虚函数，不污染 `aui0` 核心）。
    /// `attach` 仅初始化沙箱 VM（`Lib::Safe`）、节点代理（`self:id()`）、`:Script` 和 `:ScriptNow` DSL 标签与内联动作分发；
    /// 内置全局 `ui` 表需调用 `register_system_libraries` 按需暴露（默认全部启用）。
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

        /// 按 `options` 注册（或更新）内置 `ui` 系统库（默认全部启用，不含任何对外 IO）。
        /// 可重复调用以调整启用的分组；若所有分组均为 `false`，将移除全局 `ui` 表（保留 `self:id()` 与宿主注册项）。
        /// 示例：`bridge.register_system_libraries({ .dom = false, .animation = false });`
        bool register_system_libraries(SystemLibraryOptions options = {},
                                       alib0::Reporter rep = alib0::Reporter::silent());

        /// 批量注册一组具名 C++ 函数到 Lua 表 `lib`（`lib` 为空串 `""` 时直接注册到全局表）。
        /// 支持直接写 `register_library("admin", { {"toggle", fn1}, {"go", fn2} })`。
        /// @note `entries` 中的每个 `LuaFn` 仅在本次调用期间被借用；请勿提前构造并缓存 `std::initializer_list<LuaFn>`。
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
