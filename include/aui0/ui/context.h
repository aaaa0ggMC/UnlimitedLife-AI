#pragma once

#include <alib0/error.h>
#include <alib0/io.h>
#include <aui0/dsl.h>
#include <aui0/layout.h>
#include <aui0/ui/input.h>
#include <aui0/ui/data.h>
#include <aui0/ui/theme.h>
#include <aui0/ui/types.h>

#include <cstddef>
#include <functional>
#include <map>
#include <deque>
#include <set>
#include <memory>
#include <memory_resource>
#include <span>
#include <string>
#include <string_view>

namespace aui0::ui {
    class Context;
    template<class C> struct ComponentDesc;
    namespace internal {
        struct Schema;
        std::size_t dsl_live_record_count(const Context&) noexcept;
        std::size_t dsl_refresh_count(const Context&) noexcept;
        bool valid_data_path(std::string_view);
        std::size_t dsl_record_capacity(const Context&) noexcept;
    }

    class UIHandle;
    struct SwapOptions {
        bool migrate_data{false}, preserve_slots{true}, force{false};
    };
    enum class MutationResult : std::uint8_t { Applied, Unchanged, Queued, Failed };

    enum class OverlayKind : std::uint8_t { Surface, Popup, Tooltip, Modal };
    enum class OverlaySide : std::uint8_t { BelowStart, AboveCenter, Center, Viewport };
    enum class CloseReason : std::uint8_t {
        Program, Outside, Escape, Selection, Tab, AnchorHidden, ScopeExit, OwnerGone
    };
    struct OverlaySpec {
        OverlayKind kind { OverlayKind::Surface };
        alib0::ecs::Entity anchor {};
        OverlaySide side { OverlaySide::Center };
        std::int32_t z_order {};
        float gap { 4.f }, inset { 6.f };
        bool match_anchor_width {}, flip { true }, light_dismiss {}, escape {};
    };
    using OverlayCloseCallback = void (*)(Context&, alib0::ecs::Entity, alib0::ecs::Entity, CloseReason);

    /// UI 上下文：统一拥有 EntityManager（先构造后析构）与 layout::UIEngine。
    /// 负责实体/节点双向创建与销毁、UIRect 单向同步、基础控件工厂与 Tab 焦点查询。
    class Context {
    public:
        explicit Context(std::pmr::memory_resource* mr = std::pmr::get_default_resource());
        ~Context() noexcept;

        Context(const Context&) = delete;
        Context& operator=(const Context&) = delete;

        [[nodiscard]] alib0::ecs::EntityManager& ecs() noexcept { return m_ecs; }
        [[nodiscard]] const alib0::ecs::EntityManager& ecs() const noexcept { return m_ecs; }
        [[nodiscard]] layout::UIEngine& layout() noexcept { return m_layout; }
        [[nodiscard]] const layout::UIEngine& layout() const noexcept { return m_layout; }
        [[nodiscard]] layout::UINode* scene_root() const noexcept { return m_layout.root(); }
        [[nodiscard]] layout::UINode* root() const noexcept { return m_document; }
        using OverlayCloseCallback = ui::OverlayCloseCallback;
        [[nodiscard]] layout::UINode* create_overlay(layout::UINode* owner, OverlaySpec spec, layout::Style surface = {});
        bool set_overlay_open(alib0::ecs::Entity surface, bool open, CloseReason reason = CloseReason::Program);
        bool set_overlay_z(alib0::ecs::Entity surface, std::int32_t z);
        bool open_popup_at(alib0::ecs::Entity surface, layout::Point point);
        [[nodiscard]] bool overlay_open(alib0::ecs::Entity surface) const noexcept;
        [[nodiscard]] bool modal_active() const noexcept { return m_scope != 0; }
        void set_overlay_on_close(alib0::ecs::Entity surface, OverlayCloseCallback cb) noexcept;
        [[nodiscard]] const Theme& theme() const noexcept { return m_theme; }
        void set_theme(Theme theme) noexcept { m_theme = theme; }

        // ==================== DSL / 样式表 / 节点索引（一次性加载，Context 为唯一中心） ====================

        /// 从 alib0::IOContext 一次性解析 `.aui`（基于 alib0::dsl）并在 `parent`（nullptr 表示 root()）下实例化。
        /// 主题/样式表/ID 索引/类状态均由 Context 托管，解析完成后丢弃中间 alib0::dsl::Document。
        bool load(alib0::IOContext& io, layout::UINode* parent = nullptr,
                  std::string_view theme = "dark", alib0::Reporter rep = alib0::Reporter::silent());
        bool load(alib0::IOContext&& io, layout::UINode* parent = nullptr,
                  std::string_view theme = "dark", alib0::Reporter rep = alib0::Reporter::silent()) {
            return load(io, parent, theme, rep);
        }
        bool load(alib0::IOContext& io, std::string_view theme, alib0::Reporter rep = alib0::Reporter::silent()) {
            return load(io, nullptr, theme, rep);
        }
        bool load(alib0::IOContext&& io, std::string_view theme, alib0::Reporter rep = alib0::Reporter::silent()) {
            return load(io, nullptr, theme, rep);
        }
        bool load(alib0::IOContext& io, alib0::Reporter rep) { return load(io, nullptr, "dark", rep); }
        bool load(alib0::IOContext&& io, alib0::Reporter rep) { return load(io, nullptr, "dark", rep); }

        /// 便捷重载：从内存字符串视图加载（内部转为 alib0::load_entry_from_memory_view）。
        bool load_text(std::string_view source, layout::UINode* parent = nullptr,
                       std::string_view theme = "dark", alib0::Reporter rep = alib0::Reporter::silent());

        /// 原子替换 `parent`（自动解析 `ContentSlot`）的直接子节点为新 DSL 片段：
        /// 先解析并挂载新片段，全部成功后再移除旧子节点；失败时回滚新节点并保留旧界面。
        /// `theme` 为空时沿用当前主题（未设置则 `"dark"`）。
        bool replace_children(layout::UINode* parent, std::string_view source,
                              std::string_view theme = "", alib0::Reporter rep = alib0::Reporter::silent());

        /// 切换当前激活的 DSL 主题名并原地刷新所有受样式表管理的节点（零节点树重建）。
        void set_style_theme(std::string_view theme_name);
        [[nodiscard]] std::string_view style_theme() const noexcept;

        /// 仅内部使用：访问 DSL 运行时（供内部覆盖层与动画守卫使用）。
        [[nodiscard]] std::shared_ptr<dsl::internal::Runtime>& dsl_runtime() noexcept { return m_dsl; }

        /// 动态开关节点的样式类并刷新解析后的样式。
        void set_class(layout::UINode* node, std::string_view cls, bool enabled);
        void set_class(std::string_view id, std::string_view cls, bool enabled);
        [[nodiscard]] bool has_class(const layout::UINode* node, std::string_view cls) const noexcept;

        /// 按 `id` 查找由 DSL 加载的节点（已销毁或不存在返回 nullptr）。
        [[nodiscard]] layout::UINode* find(std::string_view id) noexcept;
        /// 查询节点的 DSL `id`（未注册或已销毁返回空视图）。
        [[nodiscard]] std::string_view id_of(const layout::UINode* node) const noexcept;

        /// 返回 16 字节带版本号的零开销安全句柄（定义于 `<aui0/ui/handle.h>`）。
        [[nodiscard]] inline UIHandle handle(std::string_view id) noexcept;
        [[nodiscard]] inline UIHandle handle(const layout::UINode* node) noexcept;
        [[nodiscard]] inline UIHandle handle(alib0::ecs::Entity entity) noexcept;
        [[nodiscard]] inline UIHandle operator[](std::string_view id) noexcept;

        /// 绑定 `on-click` 动作回调（可在 load 之前或之后调用）。
        void bind_action(std::string_view name, std::move_only_function<void(layout::UINode*)> fn);
        void bind_event(std::string_view action, Hook);
        using EventFallback = std::move_only_function<EventResult(std::string_view, UIHandle, const Event&)>;
        void set_event_fallback(EventFallback fn);
        EventResult invoke_action(std::string_view, alib0::ecs::Entity, const Event&);
        void set_event_reporter(alib0::Reporter rep) noexcept { m_event_reporter = rep; }
        void commit_mount(alib0::ecs::Entity, std::string_view reason);
        std::weak_ptr<void> lifetime() const noexcept { return m_lifetime; }
        std::string_view tag_of(const layout::UINode*) const noexcept;
        std::string_view part_of(const layout::UINode*) const noexcept;
        void set_part(layout::UINode*, std::string_view);
        bool retiring(alib0::ecs::Entity e) const { return m_retiring.contains(e); }
        void set_event_action(alib0::ecs::Entity, EventKind, std::string_view);
        bool interested(alib0::ecs::Entity, EventKind) const;
        bool emit_event(alib0::ecs::Entity, EventKind, EventPayload, alib0::ecs::Entity target = {});
        bool in_native_adapter() const noexcept { return m_native_adapter; }
        void set_default_action(std::move_only_function<void(std::string_view action, layout::UINode*)> fn);

        /// 读取当前 DSL 主题下的颜色/原始 token。
        [[nodiscard]] Color token_color(std::string_view var_name, Color fallback = {}) const noexcept;
        [[nodiscard]] std::string_view token_raw(std::string_view var_name) const noexcept;

        // ==================== :Mount 分层挂载 / 响应式变量 / 自定义标签 ====================

        using MountResolver = std::move_only_function<std::optional<std::string>(std::string_view name, alib0::Reporter rep)>;

        struct TagCreateInfo {
            layout::UINode* parent { nullptr };
            std::string_view tag {};
            /// 仅在工厂调用期间有效。跨回调保存时须自行复制或解码。
            std::span<const alib0::dsl::Argument> arguments {};
            alib0::Reporter rep { alib0::Reporter::silent() };

            [[nodiscard]] alib0::dsl::Value property(std::string_view key, std::size_t occurrence = 0) const noexcept {
                for (const auto& arg : arguments)
                    if (arg.key == key && occurrence-- == 0) return arg.value;
                return {};
            }
            [[nodiscard]] alib0::dsl::Value positional(std::size_t index = 0) const noexcept {
                return property({}, index);
            }
        };
        struct TagCreateResult {
            layout::UINode* node { nullptr };
            layout::UINode* mount_parent { nullptr }; ///< 为空时默认等于 node
            /// 所有挂载成功、样式和 ID 生效、旧子节点移除后，按展开后的声明顺序执行。
            std::move_only_function<void()> on_ready {};
        };
        using TagFactory = std::move_only_function<TagCreateResult(Context&, const TagCreateInfo&)>;

        /// 注册命名 `.aui` 片段，供 DSL 中的 `:Mount 'name'` 挂载（共享当前 Context 的主题/样式表/变量）。
        void register_mount(std::string_view name, std::string source);
        UIHandle mount_template(UIHandle parent, std::string_view name, const alib0::Data& props = alib0::Data{},
                                alib0::Reporter rep = alib0::Reporter::silent());
        MutationResult swap_template(UIHandle host, std::string_view name, const alib0::Data& props = alib0::Data{},
                                     SwapOptions options = {}, alib0::Reporter rep = alib0::Reporter::silent());
        /// 设置未在 register_mount 命中时的自定义解析器（如按路径通过 IOContext 加载磁盘/包内文件）。
        void set_mount_resolver(MountResolver resolver);

        /// 设置响应式变量；仅在值变化时按反向索引刷新依赖 `{{name}}` 的节点并触发 watch_var 回调。
        void set_var(std::string_view name, std::string value);
        [[nodiscard]] std::string_view var(std::string_view name, std::string_view fallback = {}) const noexcept;
        void watch_var(std::string_view name, std::move_only_function<void(std::string_view)> fn);

        /// 注册自定义 DSL 标签（如 `:MyChart`），返回的 node 会继续享受样式类、主题与变量绑定。
        void register_tag(std::string_view tag, TagFactory factory);
        template<class C> bool register_component(std::string_view, ComponentDesc<C>,
            alib0::Reporter = alib0::Reporter::silent());
        template<class C> UIHandle create_component(UIHandle, typename C::Props = {}, layout::Style = {},
            alib0::Reporter = alib0::Reporter::silent());
        UIHandle create_component(UIHandle, std::string_view, const alib0::Data& = alib0::Data(),
            layout::Style = {}, alib0::Reporter = alib0::Reporter::silent());

        /// 创建普通 UI 节点（自动挂载 BaseComponent 与 UIRect，绑定布局同步与销毁回调）。
        [[nodiscard]] layout::UINode* create(layout::UINode* parent, layout::Style style = {});

        /// 创建 Text 控件（叶节点，自动绑定内置文本测量）。
        [[nodiscard]] layout::UINode* create_text(layout::UINode* parent, std::string content,
                                                  layout::Style style = {}, Text props = {});

        /// 创建带 Visual 外观的 Panel 容器。
        [[nodiscard]] layout::UINode* create_panel(layout::UINode* parent, layout::Style style = {},
                                                   Visual visual = {});

        bool remove(layout::UINode* node);
        /// 迭代移除 `node` 逻辑内容容器（若挂有 `ContentSlot` 则解析其目标，否则为自身）的全部直接子节点。
        bool clear_children(layout::UINode* node);
        /// 迭代移除 `node` 的全部物理直接子节点（忽略 `ContentSlot`，慎用于复合控件）。
        bool clear_physical_children(layout::UINode* node);
        /// 将带版本号的 ECS Entity 解析为存活的 `UINode*`（失效返回 `nullptr`）。
        [[nodiscard]] layout::UINode* resolve(alib0::ecs::Entity entity) noexcept;
        /// 解析节点的逻辑内容容器（未挂载 `ContentSlot` 时返回自身；槽位失效时返回 `nullptr`）。
        [[nodiscard]] layout::UINode* content_node(layout::UINode* node) noexcept;
        /// 解析节点的逻辑文本节点（未挂载 `TextSlot` 时返回自身；槽位失效时返回 `nullptr`）。
        [[nodiscard]] layout::UINode* text_node(layout::UINode* node) noexcept;
        bool reparent(layout::UINode* node, layout::UINode* new_parent, std::size_t index = SIZE_MAX);
        bool set_style(layout::UINode* node, layout::Style style);
        bool set_style(std::string_view id, layout::Style style) { return set_style(find(id), style); }
        bool set_visible(layout::UINode* node, bool visible);
        bool set_visible(std::string_view id, bool visible) { return set_visible(find(id), visible); }
        [[nodiscard]] bool is_visible(const layout::UINode* node) const noexcept;
        bool set_visual(layout::UINode* node, Visual visual);
        bool set_visual(std::string_view id, Visual visual) { return set_visual(find(id), visual); }
        bool set_text(layout::UINode* node, std::string content);
        bool set_text(std::string_view id, std::string content) { return set_text(find(id), std::move(content)); }
        bool set_text_props(layout::UINode* node, Text props);
        bool invalidate_paint(layout::UINode* node);
        bool invalidate_paint(std::string_view id) { return invalidate_paint(find(id)); }
        bool invalidate_measure(layout::UINode* node);
        bool invalidate_rect(layout::UINode* node, layout::Rect local_rect);

        /// 设置自定义文本度量器（置空恢复默认等宽回退），并自动使全部现有 Text 节点重新测量。
        void set_text_measurer(TextMeasurer measurer);
        [[nodiscard]] const TextMeasurer& text_measurer() const noexcept { return m_text_measurer; }

        /// 设置外部剪贴板回调（由 UIHost / 平台宿主注入，供 TextInput / TextArea 的 Ctrl+C/X/V 使用）。
        void set_clipboard(Clipboard cb) noexcept { m_clipboard = cb; }
        [[nodiscard]] const Clipboard& clipboard() const noexcept { return m_clipboard; }

        /// 推进所有到期的 CanTick 组件（now_sec 须为单调时间）。
        /// 回调返回 false 时自动移除 CanTick；回调内可安全修改树或销毁实体。
        TickSchedule tick(double now_sec);
        [[nodiscard]] double time() const noexcept { return m_time; }

        template<class T, class... Args>
        auto attach(layout::UINode* node, Args&&... args) {
            return m_ecs.add_component<T>(node->data.get_entity(), std::forward<Args>(args)...);
        }

        template<class T>
        [[nodiscard]] T* get(const layout::UINode* node) noexcept {
            return node ? node->data.get_raw<T>() : nullptr;
        }

        template<class T>
        [[nodiscard]] T* get(std::string_view id) noexcept {
            return get<T>(find(id));
        }

        bool update(layout::Size viewport, bool discard_pixels = false);

        [[nodiscard]] layout::UINode* hit_test(layout::Point p,
                                               bool (*accept)(const layout::UINode&) noexcept = nullptr) const;

        /// 沿布局树自顶向下剪枝 hit_test 命中后，沿 parent 向上冒泡查找首个启用的 CanClick 并触发回调。
        /// 保证回调在 hit_test 结束后执行，回调内可安全修改树或销毁节点。返回是否被消费/阻断。
        bool dispatch_click(layout::Point p);
        DispatchResult dispatch_context_menu(layout::Point p);

        /// 指针按下：更新焦点、触发 CanDrag（并捕获指针）或记录按压中的 CanClick。
        EventResult dispatch_pointer_down(layout::Point p);

        /// 指针抬起：结束拖拽捕获；若仍在按压的 CanClick 节点上则触发点击。
        EventResult dispatch_pointer_up(layout::Point p);

        /// 沿布局树自顶向下剪枝 hit_test 更新悬停状态（若正在拖拽捕获则直接路由到 CanDrag）。
        /// 仅在悬停实体变化时触发 on_hover(prev, false) 与 on_hover(next, true)。返回当前悬停实体。
        alib0::ecs::Entity dispatch_pointer_move(layout::Point p);

        /// 滚轮事件：hit_test 后沿 parent 向上冒泡 CanScroll。
        EventResult dispatch_scroll(layout::Point p, float dx, float dy);

        /// 键盘事件：由 focused 沿 parent 向上冒泡 CanKey；Tab / Shift+Tab 若未被消费则自动切换焦点。
        EventResult dispatch_key(Key key, Modifiers mods = Modifiers::None);

        /// Unicode 字符输入事件：由 focused 沿 parent 向上冒泡 CanKey::on_char。
        EventResult dispatch_char(char32_t codepoint);

        /// 清除当前悬停与拖拽捕获状态（如鼠标移出窗口或窗口失焦时调用）。
        void clear_hover();
        void clear_capture();

        void set_focus(alib0::ecs::Entity e);
        void clear_focus();
        alib0::ecs::Entity focus_next(bool reverse = false);

        [[nodiscard]] alib0::ecs::Entity hovered() const noexcept { return m_hovered; }
        [[nodiscard]] alib0::ecs::Entity focused() const noexcept { return m_focused; }
        [[nodiscard]] alib0::ecs::Entity focus_before_press() const noexcept { return m_focus_before_press; }
        [[nodiscard]] Modifiers modifiers() const noexcept { return m_modifiers; }
        void set_modifiers(Modifiers mods) noexcept { m_modifiers = mods; }
        [[nodiscard]] alib0::ecs::Entity captured() const noexcept { return m_captured; }

        /// 按 CanTab (order, y_row, x) 单趟 O(K) 查找下一个（或 reverse 上一个）可聚焦实体。
        /// current 为空时返回首个（或末尾）；无可用实体时返回 Entity::null()。
        /// row_tolerance 像素以内视为同一行。
        [[nodiscard]] alib0::ecs::Entity next_tab(alib0::ecs::Entity current = {},
                                                  bool reverse = false,
                                                  float row_tolerance = 2.0f);

    private:
        friend class UIHandle;
        friend struct dsl::internal::Runtime;
        bool register_schema(std::string_view, const void*, std::shared_ptr<internal::Schema>, alib0::Reporter);
        std::map<std::string,std::shared_ptr<internal::Schema>,std::less<>> m_components;
        std::map<const void*,internal::Schema*> m_component_types;
        using NodeId = alib0::ecs::Entity;
        struct Channel {
            std::string action;
            std::map<HookId, std::shared_ptr<Hook>> hooks;
        };
        std::shared_ptr<void> m_lifetime = std::make_shared<int>();
        std::map<NodeId, std::string> m_parts;
        std::map<std::pair<NodeId, EventKind>, Channel> m_channels;
        std::map<NodeId, std::optional<double>> m_ticks;
        std::map<std::string, std::shared_ptr<Hook>, std::less<>> m_actions;
        std::shared_ptr<EventFallback> m_fallback;
        alib0::Reporter m_event_reporter {alib0::Reporter::silent()};
        std::set<NodeId> m_mounts;
        std::set<NodeId> m_retiring, m_pending_remove;
        std::deque<std::move_only_function<void()>> m_deferred;
        HookId m_generation {};
        bool m_delivering {}, m_draining {}, m_native_adapter {};
        void drain();
        bool deliver(NodeId, const Event&);
        bool legacy_action(std::string_view, layout::UINode*);
        bool click_route(layout::UINode*, layout::Point);
        void update_channel(NodeId, EventKind);
        void watch_control(NodeId);
        std::set<NodeId> m_watched;
        void hover_event(NodeId, bool, NodeId related = {});
        static void bind_node_callbacks(layout::UINode* node) noexcept;
        layout::UINode* create_physical(layout::UINode*, layout::Style);
        struct Portal {
            OverlaySpec spec;
            alib0::ecs::Entity owner, restore {};
            OverlayCloseCallback close {};
            std::uint64_t scope {}, serial {};
            bool open {};
            std::optional<layout::Point> point {};
        };
        std::map<alib0::ecs::Entity, Portal> m_portals;
        std::multimap<alib0::ecs::Entity, alib0::ecs::Entity> m_links;
        layout::UINode* m_document {};
        std::uint64_t m_scope {}, m_serial {};
        bool m_swallow_up {};
        std::vector<layout::Rect> m_damage;
        void unlink_portal(alib0::ecs::Entity);
        void refresh_scope() noexcept;
        bool remove_forest(std::span<layout::UINode* const>);
        void forget_node(NodeId) noexcept;
        void discard_stage(layout::UINode*) noexcept;
        bool reorder(layout::UINode*, const Portal&);
        bool position_overlays(layout::Size);
        bool active_layer(const layout::UINode*) const noexcept;
        bool interactive(const layout::UINode*) const noexcept;
        bool dismiss(CloseReason, const layout::UINode* hit = nullptr);

        // 声明顺序保证 m_layout 先于 m_ecs 析构，~Engine() 解绑回调期间 m_ecs 仍存活。
        alib0::ecs::EntityManager m_ecs;
        layout::UIEngine m_layout;
        alib0::ecs::Entity m_hovered {};
        std::vector<alib0::ecs::Entity> m_hover_chain {};
        std::optional<layout::Point> m_last_pointer {};
        alib0::ecs::Entity m_focused {};
        alib0::ecs::Entity m_focus_before_press {};
        Modifiers m_modifiers {};
        double m_time {};
        alib0::ecs::Entity m_pressed {};
        alib0::ecs::Entity m_captured {};
        Theme m_theme { Theme::dark() };
        TextMeasurer m_text_measurer {};
        Clipboard m_clipboard {};
        std::shared_ptr<dsl::internal::Runtime> m_dsl {};
    };

} // namespace aui0::ui
