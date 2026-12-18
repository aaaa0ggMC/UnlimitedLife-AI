#pragma once

#include <alib0/storage/slot_pool.h>

#include <cstdint>
#include <limits>
#include <memory_resource>
#include <optional>
#include <span>
#include <vector>

namespace aui0::layout {

    struct Size {
        float width {}, height {};
        bool operator==(const Size&) const = default;
    };

    /// 当前图层坐标，左闭右开。所有子节点均受祖先的布局矩形裁剪。
    struct Rect {
        float x {}, y {}, width {}, height {};
        bool operator==(const Rect&) const = default;
        [[nodiscard]] bool empty() const noexcept { return width <= 0 || height <= 0; }
    };

    /// 仅在所属 Engine 内有效。默认构造的句柄无效。
    struct NodeId {
        std::uint32_t index = UINT32_MAX;
        std::uint32_t generation {};
        bool operator==(const NodeId&) const = default;
    };

    enum class Mode : std::uint8_t { Stack, Row, Column };
    enum class Align : std::uint8_t { Start, Center, End, Stretch };
    enum class Justify : std::uint8_t { Start, Center, End, SpaceBetween };

    struct Length {
        enum class Unit : std::uint8_t { Auto, Pixel, Percent, Fill };
        float value {};
        Unit unit = Unit::Auto;
        static Length px(float n) { return {n, Unit::Pixel}; }
        static Length percent(float n) { return {n, Unit::Percent}; } ///< 50 表示 50%
        static Length fill() { return {0, Unit::Fill}; }
        bool operator==(const Length&) const = default;
    };

    struct Style {
        Mode mode = Mode::Stack;
        Length width {}, height {};
        Size min {};
        Size max {std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        float padding {}, margin {}, gap {};
        float grow {}, shrink {};
        Align align = Align::Stretch;
        Justify justify = Justify::Start;
        float x {}, y {}; ///< 相对正常位置的偏移；Stack 下可直接绝对定位
        float outset {};  ///< 阴影等超出自身边界的绘制范围，不扩展子节点裁剪区
        bool operator==(const Style&) const = default;
    };

    struct Change {
        NodeId id;
        Rect before, after;
        bool initial;
        [[nodiscard]] bool moved() const { return before.x != after.x || before.y != after.y; }
        [[nodiscard]] bool resized() const { return before.width != after.width || before.height != after.height; }
    };

    /// 借用 userdata，直至节点删除。测量仅用于叶节点，传入内容宽度（+∞ 表示自然宽度）。
    /// 回调期间只允许查询；布局通知发生在全树提交后，按先序派发。
    struct Binding {
        void* userdata {};
        Size (*measure)(void*, float) noexcept {};
        void (*on_layout)(void*, const Change&) noexcept {};
    };

    struct PaintItem {
        NodeId id;
        Rect rect; ///< 原始布局矩形
        Rect clip; ///< 已与损伤区域及祖先裁剪区求交，绘制时必须遵守
    };

    /// 一个 Engine 对应一个保留像素的图层。资源须比 Engine 长寿，单线程使用。
    class Engine {
    public:
        explicit Engine(std::pmr::memory_resource* mr = std::pmr::get_default_resource());
        Engine(const Engine&) = delete;
        Engine& operator=(const Engine&) = delete;

        [[nodiscard]] NodeId root() const noexcept { return {0, 1}; }
        [[nodiscard]] NodeId add(NodeId parent, Style style = {}, Binding binding = {});
        bool remove(NodeId id); ///< 立即删除整棵子树，下次 update 恢复旧区域
        bool set_style(NodeId id, Style style);
        bool invalidate_measure(NodeId id); ///< 内容改变，同时请求重绘
        bool invalidate_paint(NodeId id);
        [[nodiscard]] std::optional<Rect> rect(NodeId id) const noexcept;

        /// 根节点始终占满 viewport。首次布局、视口变化或缓存丢失时需要全量绘制。
        bool update(Size viewport, bool discard_pixels = false);
        /// 结果借用至下次 update；先清空所有 damage，再依次按 clip 重放 repaint。
        [[nodiscard]] std::span<const Change> changes() const noexcept { return m_changes; }
        [[nodiscard]] std::span<const Rect> damage() const noexcept { return m_damage; }
        [[nodiscard]] std::span<const PaintItem> repaint() const noexcept { return m_repaint; }

    private:
        using Index = std::uint32_t;
        static constexpr Index none = UINT32_MAX;
        struct Node {
            Style style;
            Binding binding;
            Index generation {}, parent = none, first = none, last = none, next = none;
            std::size_t begin {}, end {}; // 先序序列中的子树区间
            Rect local {}, box {}, clip {}, ink {};
            float basis {}, weight {}, natural_width = -1, measured_width = -1, measured_height {};
            bool placed {};
        };

        [[nodiscard]] bool valid(NodeId id) const noexcept;
        void rebuild_order();
        void solve_axis(bool horizontal);
        void distribute(Node& parent, bool horizontal);
        void commit(std::size_t begin, std::size_t end);
        void damage_rect(Rect rect);
        void collect_paint();

        alib0::SlotPool<Node> m_nodes;
        std::pmr::vector<Index> m_order;
        std::pmr::vector<std::size_t> m_offsets;
        std::pmr::vector<Change> m_changes;
        std::pmr::vector<Rect> m_pending, m_damage;
        std::pmr::vector<PaintItem> m_repaint;
        Size m_viewport {};
        Index m_generation = 1;
        bool m_structure = true, m_layout = true, m_updating = false;
    };

} // namespace aui0::layout
