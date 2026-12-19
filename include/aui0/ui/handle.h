#pragma once

#include <aui0/ui/anim.h>
#include <aui0/ui/context.h>
#include <aui0/ui/data.h>

#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace aui0::ui {

    /// 带版本号的零开销 UI 节点句柄（24 字节 = Context* + Entity，全部 inline，可平凡拷贝、绝不悬空）。
    /// 对失效句柄调用 setter 为安全 no-op，`if (h)` 直接通过 ECS Entity 版本号校验存活。
    class UIHandle {
    public:
        constexpr UIHandle() noexcept = default;
        inline UIHandle(Context* ctx, alib0::ecs::Entity entity) noexcept : m_ctx(ctx), m_entity(entity) {}
        inline UIHandle(Context* ctx, const layout::UINode* node) noexcept
            : m_ctx(ctx), m_entity(node ? node->data.get_entity() : alib0::ecs::Entity::null()) {}

        [[nodiscard]] inline bool valid() const noexcept {
            return m_ctx != nullptr && m_entity.is_valid() && m_ctx->ecs().is_valid(m_entity);
        }
        [[nodiscard]] inline explicit operator bool() const noexcept { return valid(); }
        [[nodiscard]] inline Context* context() const noexcept { return m_ctx; }
        [[nodiscard]] inline alib0::ecs::Entity entity() const noexcept { return m_entity; }

        [[nodiscard]] inline layout::UINode* raw() const noexcept {
            if (!valid()) return nullptr;
            auto* b = m_ctx->ecs().get_component_raw<BaseComponent>(m_entity);
            return b ? b->node : nullptr;
        }
        [[nodiscard]] inline operator layout::UINode*() const noexcept { return raw(); }

        template<class T>
        [[nodiscard]] inline T* get() const noexcept {
            if (!valid()) return nullptr;
            return m_ctx->ecs().get_component_raw<T>(m_entity);
        }

        [[nodiscard]] inline alib0::Data* data() const noexcept {
            auto* dc = get<DataComponent>();
            return dc ? &dc->data : nullptr;
        }
        UIHandle parent() const noexcept;
        std::vector<UIHandle> children() const;
        UIHandle part(std::string_view name) const;
        UIHandle slot(std::string_view name = "default") const;
        UIHandle mount_template(std::string_view name, const alib0::Data& props = alib0::Data{},
                                alib0::Reporter rep = alib0::Reporter::silent()) const {
            return valid() ? m_ctx->mount_template(*this,name,props,rep) : UIHandle{};
        }
        MutationResult swap_template(std::string_view name, const alib0::Data& props = alib0::Data{},
                                     SwapOptions options = {}, alib0::Reporter rep = alib0::Reporter::silent()) const {
            return valid() ? m_ctx->swap_template(*this,name,props,options,rep) : MutationResult::Failed;
        }
        UIHandle query(std::string_view selector) const;
        std::vector<UIHandle> query_all(std::string_view selector) const;
        UIHandle closest(std::string_view selector) const;
        UIHandle set_part(std::string_view name) const {
            if (auto* n = raw()) m_ctx->set_part(n, name);
            return *this;
        }
        std::string_view part_of() const noexcept { return valid() ? m_ctx->part_of(raw()) : std::string_view{}; }
        bool focus() const {
            if (!valid()) return false;
            m_ctx->set_focus(m_entity);
            return focused();
        }
        bool focused() const { return valid() && m_ctx->focused() == m_entity; }
        bool blur() const {
            if (!focused()) return false;
            m_ctx->clear_focus();
            return true;
        }
        UIHandle toggle_class(std::string_view cls) const { return set_class(cls, !has_class(cls)); }
        bool reparent(UIHandle dest) const {
            return valid() && dest.context() == m_ctx && m_ctx->reparent(raw(), m_ctx->content_node(dest.raw()));
        }
        std::optional<alib0::Data> get_data(std::string_view path = {}) const;
        template<class C> const typename C::Props* props() const noexcept;
        template<class C, class Fn> bool edit_props(Fn&&, alib0::Reporter = alib0::Reporter::silent()) const;
        std::optional<alib0::Data> get_prop(std::string_view) const;
        std::optional<alib0::Data> props_snapshot() const;
        bool set_prop(std::string_view, const alib0::Data&, alib0::Reporter = alib0::Reporter::silent()) const;
        bool set_props(const alib0::Data&, alib0::Reporter = alib0::Reporter::silent()) const;
        bool set_data(std::string_view path, alib0::Data value) const;
        bool erase_data(std::string_view path) const;
        template<class Fn> bool edit_data(Fn&& fn) const {
            if (!valid()) return false;
            auto copy = get_data().value_or(alib0::Data{});
            std::invoke(std::forward<Fn>(fn), copy);
            return set_data({}, std::move(copy));
        }
        HookId on(EventKind, Hook) const;
        bool off(HookId) const;
        [[nodiscard]] inline alib0::Data* ensure_data() const {
            if (!valid()) return nullptr;
            if (auto* d = data()) return d;
            return attach<DataComponent>().data();
        }
        template<class T> [[nodiscard]] inline std::optional<T> try_value() const noexcept {
            if (auto* d = data()) return d->try_to<T>();
            return std::nullopt;
        }
        template<class T> [[nodiscard]] inline T value_or(T fallback) const noexcept {
            return try_value<T>().value_or(std::move(fallback));
        }

        /// 将句柄零开销转换为具体控件视图包装（如 `m_ui["main-scroll"].as<ScrollView>()`）。
        template<class T>
        [[nodiscard]] inline T as() const noexcept { return T(*this); }

        template<class T, class... Args>
        inline UIHandle attach(Args&&... args) const {
            if (auto* n = raw()) m_ctx->attach<T>(n, std::forward<Args>(args)...);
            return *this;
        }

        /// 写入或覆盖组件（若节点已挂载 `T` 则直接赋值替换，否则挂载新组件）。
        template<class T, class... Args>
        inline UIHandle set(Args&&... args) const {
            if (auto* existing = get<T>()) *existing = T(std::forward<Args>(args)...);
            else if (auto* n = raw()) m_ctx->attach<T>(n, std::forward<Args>(args)...);
            return *this;
        }

        [[nodiscard]] inline std::string_view id() const noexcept {
            auto* n = raw();
            return n ? m_ctx->id_of(n) : std::string_view{};
        }
        [[nodiscard]] inline bool is_visible() const noexcept {
            auto* n = raw();
            return n && m_ctx->is_visible(n);
        }
        [[nodiscard]] inline bool has_class(std::string_view cls) const noexcept {
            auto* n = raw();
            return n && m_ctx->has_class(n, cls);
        }
        [[nodiscard]] inline layout::Rect rect() const noexcept {
            if (auto* r = get<UIRect>()) return r->rect;
            return {};
        }

        inline UIHandle set_style(layout::Style style) const {
            if (auto* n = raw()) (void)m_ctx->set_style(n, style);
            return *this;
        }
        /// 零开销原地编辑样式（自动校验句柄有效性、回写样式并触发 DSL 运行时覆盖标记）。
        template<class Fn>
        inline UIHandle edit_style(Fn&& fn) const {
            if (auto* n = raw()) {
                auto style = n->style;
                fn(style);
                (void)m_ctx->set_style(n, style);
            }
            return *this;
        }
        inline UIHandle set_visual(Visual visual) const {
            if (auto* n = raw()) (void)m_ctx->set_visual(n, visual);
            return *this;
        }
        inline UIHandle set_text(std::string content) const {
            if (auto* n = raw()) (void)m_ctx->set_text(n, std::move(content));
            return *this;
        }
        inline UIHandle set_text_props(Text props) const {
            if (auto* n = raw()) (void)m_ctx->set_text_props(n, std::move(props));
            return *this;
        }
        inline UIHandle set_visible(bool visible) const {
            if (auto* n = raw()) (void)m_ctx->set_visible(n, visible);
            return *this;
        }
        inline UIHandle set_class(std::string_view cls, bool enabled) const {
            if (auto* n = raw()) m_ctx->set_class(n, cls, enabled);
            return *this;
        }
        inline UIHandle invalidate_paint() const {
            if (auto* n = raw()) (void)m_ctx->invalidate_paint(n);
            return *this;
        }
        inline UIHandle animate(AnimProp prop, float target, double duration,
                                Easing easing = {}, double delay = 0.0) const {
            if (auto* n = raw()) anim::to(*m_ctx, n, prop, target, duration, easing, delay);
            return *this;
        }
        inline UIHandle animate_color(AnimProp prop, Color target, double duration,
                                      Easing easing = {}, double delay = 0.0) const {
            if (auto* n = raw()) anim::color_to(*m_ctx, n, prop, target, duration, easing, delay);
            return *this;
        }
        inline UIHandle stop_animations() const {
            if (auto* n = raw()) anim::stop(*m_ctx, n);
            return *this;
        }
        inline bool remove() const {
            auto* n = raw();
            return n && m_ctx->remove(n);
        }
        inline UIHandle clear() const {
            if (auto* n = raw()) (void)m_ctx->clear_children(n);
            return *this;
        }

        [[nodiscard]] inline UIHandle create(layout::Style style = {}) const {
            auto* n = raw();
            return n ? UIHandle(m_ctx, m_ctx->create(m_ctx->content_node(n), style)) : UIHandle{};
        }
        [[nodiscard]] inline UIHandle create_panel(layout::Style style = {}, Visual visual = {}) const {
            auto* n = raw();
            return n ? UIHandle(m_ctx, m_ctx->create_panel(m_ctx->content_node(n), style, visual)) : UIHandle{};
        }
        [[nodiscard]] inline UIHandle create_text(std::string content, layout::Style style = {}, Text props = {}) const {
            auto* n = raw();
            return n ? UIHandle(m_ctx, m_ctx->create_text(m_ctx->content_node(n), std::move(content), style, std::move(props))) : UIHandle{};
        }

        bool operator==(const UIHandle&) const = default;

    private:
        std::optional<UIHandle> instance_part(std::string_view name) const;
        Context* m_ctx { nullptr };
        alib0::ecs::Entity m_entity {};
    };

    static_assert(sizeof(UIHandle) == sizeof(Context*) + sizeof(alib0::ecs::Entity));
    static_assert(std::is_trivially_copyable_v<UIHandle>);

    inline UIHandle Context::handle(std::string_view id) noexcept { return {this, find(id)}; }
    inline UIHandle Context::handle(const layout::UINode* node) noexcept { return {this, node}; }
    inline UIHandle Context::handle(alib0::ecs::Entity entity) noexcept { return {this, entity}; }
    inline UIHandle Context::operator[](std::string_view id) noexcept { return {this, find(id)}; }

} // namespace aui0::ui
