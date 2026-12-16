#pragma once

#include <alib0/error.h>
#include <alib0/lua.h>
#include <ave0/image/canvas.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lua_painter {

    /// 已注册的 Lua Stroke 插件条目（持有 Lua 表与可选 Observer / Draw 回调句柄）
    struct RegisteredLuaStroke {
        std::string name {};
        alib0::lua::Table module_table {};
        alib0::lua::Function on_dirty {};
        alib0::lua::Function on_clear {};
        alib0::lua::Function on_destroyed {};
    };

    /// Lua 侧自定义 Stroke 桥接器：
    /// - 继承 `ave0::CanvasObserver`，将画布脏区/清空/销毁事件安全转发至已注册的 Lua Stroke 回调
    /// - 支持 `import_stroke(rel_path)` 在独立子 `ExecutionContext` 中加载外部 `.lua` Stroke 插件
    /// - 内置重入守卫与 `noexcept` 边界保护，并在 `detach()` 时安全释放所有 Lua 句柄
    class LuaStroker final : private ave0::CanvasObserver {
    public:
        LuaStroker(
            ave0::Canvas& canvas,
            alib0::lua::ExecutionContext& host_ctx,
            std::string base_dir = {}
        );
        ~LuaStroker() noexcept override;

        LuaStroker(const LuaStroker&) = delete;
        LuaStroker& operator=(const LuaStroker&) = delete;

        /// 主动解绑 Canvas 并清空全部 Lua 句柄（须在所属 `lua::State` 销毁前调用）
        void detach() noexcept;

        /// 从外部 `.lua` 文件导入 Stroke 插件（返回模块表并自动注册其 Observer 钩子）
        [[nodiscard]] std::optional<alib0::lua::Table> import_stroke(
            std::string_view rel_path,
            alib0::Reporter rep = alib0::Reporter::silent()
        );

        /// 直接注册一个 Lua Table 作为 Stroke（支持可选 `on_dirty(rect, gen)` / `on_clear(gen)` / `on_destroyed()`）
        bool register_stroke(std::string name, alib0::lua::Table module_tbl);

        [[nodiscard]] std::size_t stroke_count() const noexcept { return strokes_.size(); }
        [[nodiscard]] std::uint64_t observed_dirty_events() const noexcept { return dirty_events_; }
        [[nodiscard]] std::uint64_t observed_clear_events() const noexcept { return clear_events_; }

    private:
        void on_canvas_dirty(const ave0::CanvasDirtyRect& rect, ave0::u64 generation) noexcept override;
        void on_canvas_clear(ave0::u64 generation) noexcept override;
        void on_canvas_destroyed() noexcept override;

        [[nodiscard]] std::string resolve_stroke_path(std::string_view rel_path) const;

        ave0::Canvas* canvas_ { nullptr };
        alib0::lua::ExecutionContext* host_ctx_ { nullptr };
        std::string base_dir_ {};
        std::vector<RegisteredLuaStroke> strokes_ {};
        bool in_observer_ { false };
        std::uint64_t dirty_events_ { 0 };
        std::uint64_t clear_events_ { 0 };
    };

    /// 将 `import_stroke` / `register_stroke` / `stroke_observer_events` 绑定到 Lua 上下文
    void bind_lua_stroker(alib0::lua::ExecutionContext& ctx, LuaStroker& stroker);

} // namespace lua_painter
