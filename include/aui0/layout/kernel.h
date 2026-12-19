#pragma once

#include <alib0/storage/hive.h>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <optional>
#include <span>
#include <utility>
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

    enum class Mode : std::uint8_t { Stack, Row, Column };
    enum class Align : std::uint8_t { Start, Center, End, Stretch };
    enum class Justify : std::uint8_t { Start, Center, End, SpaceBetween };

    struct Length {
        enum class Unit : std::uint8_t { Auto, Pixel, Percent, Fill };
        float value {};
        Unit unit = Unit::Auto;
        static Length px(float n) noexcept { return {n, Unit::Pixel}; }
        static Length percent(float n) noexcept { return {n, Unit::Percent}; } ///< 50 表示 50%
        static Length fill() noexcept { return {0, Unit::Fill}; }
        bool operator==(const Length&) const = default;
    };

    /// 四边尺寸（支持 float 隐式构造，兼容 `.padding = 12` 旧写法）。
    struct Edges {
        float top {}, right {}, bottom {}, left {};

        constexpr Edges() noexcept = default;
        constexpr Edges(float all) noexcept : top(all), right(all), bottom(all), left(all) {}
        constexpr Edges(float vertical, float horizontal) noexcept
            : top(vertical), right(horizontal), bottom(vertical), left(horizontal) {}
        constexpr Edges(float t, float r, float b, float l) noexcept
            : top(t), right(r), bottom(b), left(l) {}

        static constexpr Edges all(float v) noexcept { return {v, v, v, v}; }
        static constexpr Edges xy(float h, float v) noexcept { return {v, h, v, h}; }
        static constexpr Edges trbl(float t, float r, float b, float l) noexcept { return {t, r, b, l}; }

        [[nodiscard]] constexpr float horizontal() const noexcept { return left + right; }
        [[nodiscard]] constexpr float vertical() const noexcept { return top + bottom; }
        [[nodiscard]] constexpr float max_side() const noexcept { return std::max({top, right, bottom, left}); }
        [[nodiscard]] constexpr bool empty() const noexcept {
            return top == 0.f && right == 0.f && bottom == 0.f && left == 0.f;
        }
        explicit constexpr operator bool() const noexcept { return !empty(); }
        bool operator==(const Edges&) const = default;
    };

    struct Style {
        Mode mode = Mode::Stack;
        Length width {}, height {};
        Size min {};
        Size max {std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        Edges padding {}, margin {};
        float gap {};
        float grow {}, shrink {};
        Align align = Align::Stretch;
        Justify justify = Justify::Start;
        float x {}, y {}; ///< 相对正常位置的偏移；Stack 下可直接绝对定位
        float outset {};  ///< 阴影等超出自身边界的绘制范围，不扩展子节点裁剪区
        float rotation {}; ///< 布局后顺时针旋转（度），不影响兄弟分配
        Point pivot {.5f, .5f}; ///< 局部宽高的比例，默认中心
        Point scale {1.f, 1.f}; ///< 布局后绕 pivot 缩放（不影响兄弟分配，变更零重排）
        float opacity {1.f}; ///< 不透明度 [0, 1]，向子树级联相乘（变更零重排）
        std::int32_t z_order {0}; ///< 同父兄弟局部叠放顺序（CSS z-index 语义，变更零重排，仅在父节点存在非 0 子节点时排序）
        bool clip_children { true }; ///< 为 false 时不对子节点裁剪自身边界（用于阴影与悬停放大）
        bool hidden { false }; ///< 为 true 时不参与布局分配、绘制与命中测试（保留节点与子树状态）
        bool operator==(const Style&) const = default;
    };

    /// 非轴对齐祖先的精确裁剪链；随 Node 存放于 Hive 中，仅在节点存活且未重建裁剪链期间有效。
    struct Clip {
        Transform transform;
        Size size;
        const Clip* parent {};
        bool operator==(const Clip&) const = default;
    };

    struct LayoutStats {
        std::size_t measured {}, arranged {}, committed {}; ///< 测量/分配按轴计，提交按节点计
    };

    template<class T>
    struct Node;

    template<class T>
    struct Change {
        Node<T>* node {};
        Rect before, after;
        bool initial {};
        Transform before_transform {}, after_transform {};
        [[nodiscard]] bool rotated() const noexcept {
            return before_transform.c != after_transform.c || before_transform.s != after_transform.s;
        }
        [[nodiscard]] bool transformed() const noexcept { return before_transform != after_transform; }
        [[nodiscard]] bool moved() const noexcept { return before.x != after.x || before.y != after.y; }
        [[nodiscard]] bool resized() const noexcept { return before.width != after.width || before.height != after.height; }
    };

    template<class T>
    struct PaintItem {
        Node<T>* node {};
        Rect rect; ///< 未旋转的布局矩形
        Rect clip; ///< 图层空间保守裁剪框；旋转时还须遵守 mask
        Transform transform {};
        const Clip* mask {};
        float outset {};

        [[nodiscard]] bool covers(Point p) const noexcept {
            if (p.x < clip.x || p.y < clip.y || p.x >= clip.x + clip.width || p.y >= clip.y + clip.height) {
                return false;
            }
            auto inside = [p](Transform t, Size size, float d) noexcept {
                const auto q = t.unmap(p);
                return q.x >= -d && q.y >= -d && q.x < size.width + d && q.y < size.height + d;
            };
            if (!inside(transform, {rect.width, rect.height}, outset)) return false;
            for (const Clip* m = mask; m; m = m->parent) {
                if (!inside(m->transform, m->size, 0)) return false;
            }
            return true;
        }
    };

    /// 可选 payload 约束：均通过编译期 if constexpr 按需调用，无 RTTI / 虚函数开销。
    template<class T>
    concept HasMeasure = requires(const T& t, float max_width) {
        { t.has_measure() } noexcept -> std::convertible_to<bool>;
        { t.measure(max_width) } noexcept -> std::same_as<Size>;
    };

    template<class T>
    concept HasOnLayout = requires(const T& t, const Change<T>& c) {
        { t.on_layout(c) } noexcept;
    };

    template<class T>
    concept HasOnDestroy = requires(T& t, Node<T>* n) {
        { t.on_destroy(n) } noexcept;
    };

    template<class T>
    concept HasOnAttach = requires(T& t, Node<T>* n) {
        { t.on_attach(n) } -> std::convertible_to<bool>;
    };

    template<class T>
    concept LayoutPayload = std::move_constructible<T>;

    template<class T>
        requires LayoutPayload<T>
    class Engine;

    enum class DirtyFlag : std::uint8_t {
        None          = 0,
        MeasureX      = 1u << 0,
        MeasureY      = 1u << 1,
        ArrangeX      = 1u << 2,
        ArrangeY      = 1u << 3,
        Commit        = 1u << 4,
        SubtreeX      = 1u << 5, ///< 至少一个后代带有 MeasureX 或 ArrangeX
        SubtreeY      = 1u << 6, ///< 至少一个后代带有 MeasureY 或 ArrangeY
        SubtreeCommit = 1u << 7, ///< 至少一个后代带有 Commit
    };

    constexpr std::uint8_t dirty_bits(DirtyFlag f) noexcept { return static_cast<std::uint8_t>(f); }

    /// 布局树节点，由 Engine 的 Hive 托管。
    /// Node* 为非拥有借用指针：节点存活期间地址稳定，删除后立即失效（严禁传入已销毁指针）。
    /// 外部跨帧/持久引用请统一保存带版本的 ECS Entity。
    template<class T>
    struct Node {
        T data;
        Node<T>* parent {};
        std::pmr::vector<Node<T>*> next_layer;
        Style style {};

        Rect local {}, box {}, clip {}, ink {};
        Size basis {};
        double weight {};
        float allocation {}, natural_width = -1, measured_width = -1, measured_height {};
        Transform world {};
        float angle {};
        Point world_scale {1.f, 1.f};
        float world_opacity {1.f};
        Clip own_mask {};
        const Clip* child_mask {};

        // 缓存 Hive 槽位定位（block + index），使 remove 实现真 O(1) erase_discard。
        void* slot_block {};
        std::size_t slot_index {};

        std::uint8_t dirty {};
        bool placed {};
        bool has_z_children {}; ///< 快路径标记：仅当存在 style.z_order != 0 的直接子节点时为 true

        template<class... Args>
        Node(std::pmr::memory_resource* mr, Node<T>* parent_node, Style node_style, Args&&... args)
            : data(std::forward<Args>(args)...)
            , parent(parent_node)
            , next_layer(mr)
            , style(node_style) {}

        Node(const Node&) = delete;
        Node& operator=(const Node&) = delete;
    };

    /// 一个 Engine 对应一个保留像素的图层。
    /// memory_resource 与 payload 引用的外部状态（如 EntityManager）须比 Engine 长寿，单线程使用。
    /// 节点存储在 Hive 中（trim_empty_blocks = true），增删与 reparent 均为局部增量。
    template<class T>
        requires LayoutPayload<T>
    class Engine {
    public:
        static constexpr alib0::HiveOptions hive_options {
            .min_block_words = 1,
            .max_block_words = 64,
            .trim_empty_blocks = true,
            .min_block_slots = 16,
        };

        explicit Engine(T root_data, std::pmr::memory_resource* mr = std::pmr::get_default_resource());
        explicit Engine(std::pmr::memory_resource* mr = std::pmr::get_default_resource())
            requires std::default_initializable<T>;
        /// 无分配后序解绑并销毁全部节点（含 root），若 T 满足 HasOnDestroy 则逐一通知。
        ~Engine() noexcept;

        Engine(const Engine&) = delete;
        Engine& operator=(const Engine&) = delete;

        [[nodiscard]] Node<T>* root() const noexcept { return m_root; }
        [[nodiscard]] std::size_t node_count() const noexcept { return m_nodes.size(); }

        /// 添加子节点。调用方须保证 parent 为本 Engine 中仍存活的节点指针。
        /// 若 HasOnAttach 返回 false 或抛出异常，节点会被回滚且返回 nullptr。
        [[nodiscard]] Node<T>* add(Node<T>* parent, Style style, T data);
        [[nodiscard]] Node<T>* add(Node<T>* parent, Style style = {})
            requires std::default_initializable<T>;

        template<class... Args>
            requires std::constructible_from<T, Args...>
        [[nodiscard]] Node<T>* emplace(Node<T>* parent, Style style, Args&&... args) {
            return add(parent, style, T(std::forward<Args>(args)...));
        }

        /// 立即删除整棵子树（无分配后序触发 HasOnDestroy），清空旧 changes/repaint，下次 update 恢复旧区域。
        bool remove(Node<T>* node);

        /// 将 node（连同整棵子树）移动到 new_parent->next_layer 的 index 位置（SIZE_MAX 表示末尾）。
        /// 当 new_parent == node->parent 时仅调整兄弟顺序并产生 damage。禁止移动 root 或形成环。
        bool reparent(Node<T>* node, Node<T>* new_parent, std::size_t index = SIZE_MAX);

        // Exchange whole child lists of disjoint, non-measured containers. The caller
        // pairs a live tree with a detached staging tree; no allocation after validation.
        using Exchange = std::pair<Node<T>*,Node<T>*>;
        bool exchange_children(std::span<const Exchange> pairs) noexcept {
            if (m_phase != Phase::Idle || !m_root) return false;
            for (auto [a,b] : pairs) {
                if (!a || !b || node_has_measure(a) || node_has_measure(b) ||
                    a->next_layer.get_allocator()!=b->next_layer.get_allocator()) return false;
                for (auto* p=a; p; p=p->parent) if (p==b) return false;
                for (auto* p=b; p; p=p->parent) if (p==a) return false;
            }
            for (auto [a,b] : pairs) {
                a->next_layer.swap(b->next_layer);
                std::swap(a->has_z_children,b->has_z_children);
                for (auto* parent : {a,b}) {
                    for (auto* n : parent->next_layer) {
                        n->parent = parent;
                        mark_dirty(n,dirty_bits(DirtyFlag::Commit));
                    }
                    mark_dirty(parent,dirty_bits(DirtyFlag::MeasureX) | dirty_bits(DirtyFlag::MeasureY) |
                                      dirty_bits(DirtyFlag::ArrangeX) | dirty_bits(DirtyFlag::ArrangeY));
                }
            }
            m_full_paint = m_structure_dirty = true;
            return true;
        }

        bool set_style(Node<T>* node, Style style);
        bool invalidate_measure(Node<T>* node); ///< 内容改变，同时请求重绘
        bool invalidate_paint(Node<T>* node);
        /// 仅标记 node 局部坐标系下的子矩形为脏（经 world 映射并裁到 node->clip），适用于光标闪烁等局部更新。
        bool invalidate_rect(Node<T>* node, Rect local_rect);
        /// 将屏幕空间矩形并入下次 update() 的脏区（仅在 Idle 期生效）。
        void invalidate_screen_rect(Rect rect) {
            if (m_phase == Phase::Idle && !rect.empty()) m_pending.push_back(rect);
        }
        /// 预留 m_pending 容量（供跨树删除事务在不可回滚阶段前完成全部内存分配）。
        bool reserve_pending(std::size_t extra) {
            if (m_phase != Phase::Idle) return false;
            m_pending.reserve(m_pending.size() + extra);
            return true;
        }

        [[nodiscard]] std::optional<Rect> rect(const Node<T>* node) const noexcept;
        [[nodiscard]] std::optional<Transform> transform(const Node<T>* node) const noexcept;
        [[nodiscard]] std::optional<Rect> bounds(const Node<T>* node) const noexcept; ///< 旋转后外接框，不含阴影和裁剪
        [[nodiscard]] LayoutStats stats() const noexcept { return m_stats; }

        /// 沿布局树自顶向下剪枝、逆序（高 z_order / 后添加者优先）反查命中的节点。
        /// `descend(const Node<T>&)` 返回 false 时立即跳过该节点及其整棵子树；
        /// `accept(const Node<T>&)` 返回 false 时跳过该节点自身但仍检查子节点与下层兄弟。
        /// 禁止在回调中重入或修改布局树；结构变更后、下次 update 前返回 nullptr。
        template<class Visit, class Accept>
        [[nodiscard]] Node<T>* hit_test_if(Point layer_point, Visit&& descend, Accept&& accept) const;

        /// 沿布局树自顶向下剪枝、逆序（最上层优先）反查命中的节点。
        /// accept 为空时接受所有命中节点；返回 false 时跳过该节点自身但仍检查其子节点与下层兄弟。
        /// 禁止在 accept 回调中递归调用 hit_test；结构变更后、下次 update 前返回 nullptr。
        [[nodiscard]] Node<T>* hit_test(Point layer_point,
                                        bool (*accept)(const Node<T>&) noexcept = nullptr) const;

        /// 根节点始终占满 viewport（忽略自身的宽高、min/max、margin 与 x/y）。
        /// 首次布局、视口变化或缓存丢失时需要全量绘制；discard_pixels 仅强制全量重绘，不强制重排。
        bool update(Size viewport, bool discard_pixels = false);

        /// 结果借用至下次 update() 或 remove()；先清空所有 damage，再依次按 clip 重放 repaint。
        [[nodiscard]] std::span<const Change<T>> changes() const noexcept { return m_changes; }
        [[nodiscard]] std::span<const Rect> damage() const noexcept { return m_damage; }
        [[nodiscard]] std::span<const PaintItem<T>> repaint() const noexcept { return m_repaint; }

    private:
        enum class Phase : std::uint8_t { Idle, Mutating, Updating, HitTesting, Notifying, Destroying };

        struct Frame {
            Node<T>* node {};
            std::size_t index {};
            bool forced {};
            std::size_t z_offset {};
            std::size_t z_count {};
        };

        using HiveType = alib0::Hive<Node<T>, hive_options>;
        using HiveIter = typename HiveType::iterator;

        [[nodiscard]] static HiveIter iter_of(Node<T>* node) noexcept;
        [[nodiscard]] static bool node_has_measure(const Node<T>* node) noexcept;
        static void refresh_z_flag(Node<T>* parent) noexcept;
        void init_root(T&& root_data);
        void destroy_subtree_noalloc(Node<T>* root_node) noexcept;
        void mark_dirty(Node<T>* node, std::uint8_t flags) noexcept;
        void solve_axis(bool horizontal, bool full);
        void measure_node(Node<T>& node, bool horizontal, bool full);
        void distribute_node(Node<T>& parent, bool horizontal, bool full);
        bool commit_node(Node<T>& node);
        void commit_tree(bool full);
        void damage_rect(Rect rect);
        void collect_paint();

        std::pmr::memory_resource* m_mr;
        HiveType m_nodes;
        Node<T>* m_root {};
        mutable std::pmr::vector<Frame> m_stack;
        mutable std::pmr::vector<Node<T>*> m_z_scratch;
        std::pmr::vector<Change<T>> m_changes;
        std::pmr::vector<Rect> m_pending, m_damage;
        std::pmr::vector<PaintItem<T>> m_repaint;
        Size m_viewport {};
        LayoutStats m_stats {};
        mutable Phase m_phase = Phase::Idle;
        bool m_full_layout = true, m_full_paint = true, m_structure_dirty = true;
    };

} // namespace aui0::layout
