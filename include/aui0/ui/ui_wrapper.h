#pragma once

#include <alib0/ecs/entity_manager.h>
#include <aui0/layout/kernel.h>

namespace aui0::ui {

    struct UIWrapper;

    /// 每个 UI 实体挂载的基础组件，统一存放布局节点指针与内核级回调，UIWrapper 自身不存储额外字段。
    /// 保持精简：输入事件等上层行为由独立 ECS 组件与 Context 路由承载。
    struct BaseComponent {
        layout::Node<UIWrapper>* node { nullptr };
        layout::Size (*measure_fn)(alib0::ecs::EntityWrapper, float) noexcept { nullptr };
        void (*on_layout_fn)(alib0::ecs::EntityWrapper, const layout::Change<UIWrapper>&) noexcept { nullptr };
        void (*on_destroy_fn)(alib0::ecs::EntityWrapper) noexcept { nullptr };
    };

    /// 增强版 EntityWrapper：仅持有 EntityWrapper（EntityManager& + Entity），无额外状态、永不为空引用。
    struct UIWrapper : alib0::ecs::EntityWrapper {
        using EntityWrapper::EntityWrapper;

        [[nodiscard]] BaseComponent* base() const noexcept {
            return get_raw<BaseComponent>();
        }

        [[nodiscard]] layout::Node<UIWrapper>* node() const noexcept {
            auto* b = base();
            return b ? b->node : nullptr;
        }

        /// 维护「一实体一节点」不变量：拒绝无效实体与重复绑定。
        [[nodiscard]] bool on_attach(layout::Node<UIWrapper>* n) {
            if (!is_valid() || n == nullptr) return false;
            if (auto* b = base()) {
                if (b->node != nullptr && b->node != n) return false;
                b->node = n;
                return true;
            }
            add<BaseComponent>(BaseComponent{.node = n});
            return true;
        }

        [[nodiscard]] bool has_measure() const noexcept {
            auto* b = base();
            return b != nullptr && b->measure_fn != nullptr;
        }

        [[nodiscard]] layout::Size measure(float max_width) const noexcept {
            auto* b = base();
            return b && b->measure_fn ? b->measure_fn(*this, max_width) : layout::Size{};
        }

        void on_layout(const layout::Change<UIWrapper>& change) const noexcept {
            if (auto* b = base(); b && b->on_layout_fn) b->on_layout_fn(*this, change);
        }

        /// 先校验绑定并清零 node，再调用回调，防止回调移除组件或销毁实体后发生悬空写入。
        void on_destroy(layout::Node<UIWrapper>* n) const noexcept {
            if (!is_valid() || n == nullptr) return;
            auto* b = base();
            if (!b || b->node != n) return;
            const auto fn = b->on_destroy_fn;
            b->node = nullptr;
            if (fn) fn(*this);
        }
    };

    static_assert(layout::LayoutPayload<UIWrapper>);
    static_assert(layout::HasOnAttach<UIWrapper>);
    static_assert(layout::HasMeasure<UIWrapper>);
    static_assert(layout::HasOnLayout<UIWrapper>);
    static_assert(layout::HasOnDestroy<UIWrapper>);

} // namespace aui0::ui
