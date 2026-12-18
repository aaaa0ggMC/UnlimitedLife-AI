#pragma once

#include <aui0/layout.h>
#include <aui0/ui/types.h>

#include <cstddef>
#include <memory_resource>
#include <string>

namespace aui0::ui {

    /// UI 上下文：统一拥有 EntityManager（先构造后析构）与 layout::UIEngine。
    /// 负责实体/节点双向创建与销毁、UIRect 单向同步、基础控件工厂与 Tab 焦点查询。
    class Context {
    public:
        explicit Context(std::pmr::memory_resource* mr = std::pmr::get_default_resource());
        ~Context() noexcept = default;

        Context(const Context&) = delete;
        Context& operator=(const Context&) = delete;

        [[nodiscard]] alib0::ecs::EntityManager& ecs() noexcept { return m_ecs; }
        [[nodiscard]] const alib0::ecs::EntityManager& ecs() const noexcept { return m_ecs; }
        [[nodiscard]] layout::UIEngine& layout() noexcept { return m_layout; }
        [[nodiscard]] const layout::UIEngine& layout() const noexcept { return m_layout; }
        [[nodiscard]] layout::UINode* root() const noexcept { return m_layout.root(); }

        /// 创建普通 UI 节点（自动挂载 BaseComponent 与 UIRect，绑定布局同步与销毁回调）。
        [[nodiscard]] layout::UINode* create(layout::UINode* parent, layout::Style style = {});

        /// 创建 Text 控件（叶节点，自动绑定内置文本测量）。
        [[nodiscard]] layout::UINode* create_text(layout::UINode* parent, std::string content,
                                                  layout::Style style = {}, Text props = {});

        /// 创建带 Visual 外观的 Panel 容器。
        [[nodiscard]] layout::UINode* create_panel(layout::UINode* parent, layout::Style style = {},
                                                   Visual visual = {});

        bool remove(layout::UINode* node);
        bool reparent(layout::UINode* node, layout::UINode* new_parent, std::size_t index = SIZE_MAX);
        bool set_style(layout::UINode* node, layout::Style style);
        bool set_visual(layout::UINode* node, Visual visual);
        bool set_text(layout::UINode* node, std::string content);
        bool set_text_props(layout::UINode* node, Text props);
        bool invalidate_paint(layout::UINode* node);
        bool invalidate_measure(layout::UINode* node);
        bool invalidate_rect(layout::UINode* node, layout::Rect local_rect);

        /// 设置自定义文本度量器（置空恢复内置 8x8 字体），并自动使全部现有 Text 节点重新测量。
        void set_text_measurer(TextMeasurer measurer);

        /// 推进所有到期的 CanTick 组件（now_sec 须为单调时间）。
        /// 回调返回 false 时自动移除 CanTick；回调内可安全修改树或销毁实体。
        TickSchedule tick(double now_sec);

        template<class T, class... Args>
        auto attach(layout::UINode* node, Args&&... args) {
            return m_ecs.add_component<T>(node->data.get_entity(), std::forward<Args>(args)...);
        }

        template<class T>
        [[nodiscard]] T* get(const layout::UINode* node) noexcept {
            return node ? node->data.get_raw<T>() : nullptr;
        }

        bool update(layout::Size viewport, bool discard_pixels = false);

        [[nodiscard]] layout::UINode* hit_test(layout::Point p,
                                               bool (*accept)(const layout::UINode&) noexcept = nullptr) const;

        /// 沿布局树自顶向下剪枝 hit_test 命中后，沿 parent 向上冒泡查找首个启用的 CanClick 并触发回调。
        /// 保证回调在 hit_test 结束后执行，回调内可安全修改树或销毁节点。返回是否被消费/阻断。
        bool dispatch_click(layout::Point p);

        /// 沿布局树自顶向下剪枝 hit_test 更新悬停状态，沿 parent 找到首个启用的 CanHover。
        /// 仅在悬停实体变化时触发 on_hover(prev, false) 与 on_hover(next, true)。返回当前悬停实体。
        alib0::ecs::Entity dispatch_pointer_move(layout::Point p);

        /// 清除当前悬停状态（如鼠标移出窗口或窗口失焦时调用）。
        void clear_hover();

        [[nodiscard]] alib0::ecs::Entity hovered() const noexcept { return m_hovered; }

        /// 按 CanTab (order, y_row, x) 单趟 O(K) 查找下一个（或 reverse 上一个）可聚焦实体。
        /// current 为空时返回首个（或末尾）；无可用实体时返回 Entity::null()。
        /// row_tolerance 像素以内视为同一行。
        [[nodiscard]] alib0::ecs::Entity next_tab(alib0::ecs::Entity current = {},
                                                  bool reverse = false,
                                                  float row_tolerance = 2.0f);

    private:
        static void bind_node_callbacks(layout::UINode* node) noexcept;

        // 声明顺序保证 m_layout 先于 m_ecs 析构，~Engine() 解绑回调期间 m_ecs 仍存活。
        alib0::ecs::EntityManager m_ecs;
        layout::UIEngine m_layout;
        alib0::ecs::Entity m_hovered {};
        TextMeasurer m_text_measurer {};
    };

} // namespace aui0::ui
