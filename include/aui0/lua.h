#pragma once

#include <alib0/error.h>
#include <alib0/io.h>
#include <alib0/lua.h>
#include <aui0/ui.h>

#include <memory>
#include <string_view>

namespace aui0::lua {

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

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };

} // namespace aui0::lua
