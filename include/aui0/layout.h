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

    struct Point {
        float x {}, y {};
        bool operator==(const Point&) const = default;
    };

    /// 局部原点为控件左上角，旋转和平移均已包含祖先变换。
    struct Transform {
        float c = 1, s = 0, tx = 0, ty = 0;
        bool operator==(const Transform&) const = default;
        [[nodiscard]] Point map(Point p) const noexcept {
            return {tx + (c * p.x - s * p.y), ty + (s * p.x + c * p.y)};
        }
        [[nodiscard]] Point unmap(Point p) const noexcept {
            return {c * (p.x - tx) + s * (p.y - ty), c * (p.y - ty) - s * (p.x - tx)};
        }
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
        float rotation {}; ///< 布局后顺时针旋转（度），不影响兄弟分配
        Point pivot {.5f, .5f}; ///< 局部宽高的比例，默认中心
        bool operator==(const Style&) const = default;
    };

    struct Change {
        NodeId id;
        Rect before, after;
        bool initial;
        Transform before_transform {}, after_transform {};
        [[nodiscard]] bool rotated() const {
            return before_transform.c != after_transform.c || before_transform.s != after_transform.s;
        }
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

    /// 非轴对齐祖先的精确裁剪链；仅在本轮绘制中借用。
    struct Clip {
        Transform transform;
        Size size;
        const Clip* parent;
    };

    struct PaintItem {
        NodeId id;
        Rect rect; ///< 未旋转的布局矩形
        Rect clip; ///< 图层空间保守裁剪框；旋转时还须遵守 mask
        Transform transform {};
        const Clip* mask {};
        float outset {};
        [[nodiscard]] bool covers(Point layer_point) const noexcept;
    };

    struct LayoutStats {
        std::size_t measured {}, arranged {}, committed {}; ///< 测量/分配按轴计，提交按节点计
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
        [[nodiscard]] std::optional<Transform> transform(NodeId id) const noexcept;
        [[nodiscard]] std::optional<Rect> bounds(NodeId id) const noexcept; ///< 旋转后外接框，不含阴影和裁剪
        [[nodiscard]] LayoutStats stats() const noexcept { return m_stats; }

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
            Size basis {};
            float allocation {}, weight {}, natural_width = -1, measured_width = -1, measured_height {};
            Transform world {};
            float angle {};
            const Clip* child_mask {};
            bool placed {};
        };

        // 先序下标去重。向上弹出最大下标，向下弹出最小下标；只扫描脏 word 区间。
        struct Dirty {
            alib0::BitSet bits;
            std::size_t first = SIZE_MAX, last = 0;
            explicit Dirty(std::pmr::memory_resource* mr) : bits(0, mr) {}
            void mark(std::size_t pos);
            [[nodiscard]] std::optional<std::size_t> pop(bool reverse = false);
            void clear();
        };
        struct Axis {
            Dirty measure, arrange;
            explicit Axis(std::pmr::memory_resource* mr) : measure(mr), arrange(mr) {}
        };

        [[nodiscard]] bool valid(NodeId id) const noexcept;
        void rebuild_order();
        void solve_axis(bool horizontal, bool full);
        void measure(Node& node, bool horizontal, bool full);
        void distribute(Node& parent, bool horizontal, bool full);
        void commit(std::size_t begin, std::size_t end);
        void damage_rect(Rect rect);
        void collect_paint();

        alib0::SlotPool<Node> m_nodes;
        std::pmr::vector<Index> m_order;
        Axis m_x, m_y;
        Dirty m_commit;
        std::pmr::vector<Clip> m_masks;
        std::pmr::vector<Change> m_changes;
        std::pmr::vector<Rect> m_pending, m_damage;
        std::pmr::vector<PaintItem> m_repaint;
        Size m_viewport {};
        LayoutStats m_stats {};
        Index m_generation = 1;
        bool m_structure = true, m_updating = false;
    };

} // namespace aui0::layout
