#pragma once

#include <alib0/dsl.h>
#include <alib0/error.h>
#include <aui0/ui/context.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace aui0::dsl {

    /// 基于 `alib0::dsl`（SIMD 可选、零拷贝、pmr、统一 Reporter）的轻量声明式 `.aui` UI 文档。
    /// 语法完全遵循 `alib0::dsl`（`:Tag pos k=v { ... }`）：
    /// - `:Theme dark --bg=#08090c --panel=#181b22`（或块内 `:Var --bg #08090c`）
    /// - `:Style '.card' background='var(--panel)' radius=16 padding='18'`（支持 `.a.b` 与 `.a:hover`）
    /// - `:Box` / `:Row` / `:Col` / `:Text` / `:Button` / `:Scroll` / `:Canvas` / `:Icon`
    /// - `id=...`、`class='a b'`、位置参数（`:Text` / `:Button` 的第一个位置参数为 `text`，`:Icon` 为 `path`）、`on-click=...`
    /// 后续接入 `alib0::lua` 时只需在 `bind_action` / `set_default_action` 中转发给脚本即可。
    class Document {
    public:
        Document();
        ~Document() noexcept;
        Document(Document&&) noexcept;
        Document& operator=(Document&&) noexcept;

        Document(const Document&) = delete;
        Document& operator=(const Document&) = delete;

        /// 基于 `alib0::dsl::Document` 解析 `.aui` 源码并在 `parent` 下实例化节点树；
        /// 失败时返回 false 并通过 `rep` 上报错误（`alib0::ErrorDsl`）。
        bool load(
            ui::Context& ctx,
            layout::UINode* parent,
            std::string_view source,
            std::string_view theme = "dark",
            alib0::Reporter rep = alib0::Reporter::silent()
        );

        /// 切换当前主题并原地刷新所有已绑定节点的样式（零节点树重建）。
        void set_theme(ui::Context& ctx, std::string_view theme_name);

        /// 获取当前激活的主题名。
        [[nodiscard]] std::string_view theme() const noexcept;

        /// 动态开关节点的样式类并刷新解析后的样式。
        void set_class(ui::Context& ctx, layout::UINode* node, std::string_view cls, bool enabled);
        void set_class(ui::Context& ctx, std::string_view id, std::string_view cls, bool enabled);
        [[nodiscard]] bool has_class(const ui::Context& ctx, layout::UINode* node, std::string_view cls) const noexcept;

        /// 按 `#id` 查找已创建的节点（若已销毁或不存在返回 nullptr）。
        [[nodiscard]] layout::UINode* find(ui::Context& ctx, std::string_view id) const noexcept;

        /// 绑定 `on-click: "<name>"` 动作回调（可在 load 之前或之后调用）。
        void bind_action(std::string_view name, std::move_only_function<void(layout::UINode*)> fn);

        /// 设置未显式绑定时的默认动作兜底回调（供外部路由器或 Lua 脚本桥接使用）。
        void set_default_action(std::move_only_function<void(std::string_view action, layout::UINode*)> fn);

        /// 读取当前主题下的颜色 token（如 `--ag-accent`）；未找到或无法解析时返回 fallback。
        [[nodiscard]] ui::Color token_color(std::string_view var_name, ui::Color fallback = {}) const noexcept;

        /// 读取当前主题下的原始 token 字符串；未找到返回空视图。
        [[nodiscard]] std::string_view token_raw(std::string_view var_name) const noexcept;

        /// 解析单条 CSS 风格颜色字符串（#rgb/#rrggbb/#rrggbbaa/rgb()/rgba()/transparent）。
        [[nodiscard]] static bool parse_color(std::string_view text, ui::Color& out) noexcept;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };

} // namespace aui0::dsl
