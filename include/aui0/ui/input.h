#pragma once

#include <alib0/ecs/entity.h>
#include <aui0/layout/kernel.h>

#include <cstdint>
#include <functional>
#include <alib0/data/kernel.h>
#include <array>
#include <variant>

namespace aui0::ui {

    /// 平台无关按键枚举（数值对齐 GLFW / ave0::KeyCode，可直接强转转发）。
    enum class Key : std::uint16_t {
        Unknown   = 0,
        Space     = 32,
        A         = 65,
        C         = 67,
        V         = 86,
        X         = 88,
        Y         = 89,
        Z         = 90,
        Escape    = 256,
        Enter     = 257,
        Tab       = 258,
        Backspace = 259,
        Insert    = 260,
        Delete    = 261,
        Right     = 262,
        Left      = 263,
        Down      = 264,
        Up        = 265,
        PageUp    = 266,
        PageDown  = 267,
        Home      = 268,
        End       = 269,
    };

    enum class Modifiers : std::uint8_t {
        None    = 0,
        Shift   = 1u << 0,
        Control = 1u << 1,
        Alt     = 1u << 2,
        Super   = 1u << 3,
    };

    constexpr Modifiers operator|(Modifiers a, Modifiers b) noexcept {
        return static_cast<Modifiers>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
    }
    constexpr Modifiers operator&(Modifiers a, Modifiers b) noexcept {
        return static_cast<Modifiers>(static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
    }
    constexpr bool has_mod(Modifiers mods, Modifiers flag) noexcept {
        return (static_cast<std::uint8_t>(mods) & static_cast<std::uint8_t>(flag)) != 0;
    }

    /// 统一事件分发结果：Consume 表示 UI 已吞掉，Pass 表示可继续交给下层图层或 3D 场景。
    enum class EventResult : std::uint8_t {
        Pass = 0,
        Consume = 1,
    };

    class UIHandle;
    enum class EventKind : std::uint8_t {
        Click, ContextMenu, Enter, Leave, Drag, Scroll, Key, Char,
        Focus, Blur, Change, Submit, Mount, Unmount, Tick
    };
    struct PointerEvent { layout::Point pos; };
    struct RelatedEvent { alib0::ecs::Entity related; };
    struct DragEvent { layout::Point layer_pos; bool active, ended, cancelled; };
    struct ScrollEvent { layout::Point pos; float dx, dy; };
    struct KeyEvent { Key key; };
    struct CharEvent { char32_t codepoint; };
    struct ChangeEvent { std::optional<alib0::Data> old, value; std::string origin, path; };
    struct SubmitEvent { alib0::Data value; };
    struct LifecycleEvent { std::string reason; alib0::ecs::Entity instance {}; };
    struct TickEvent { double dt, now; };
    using EventPayload = std::variant<PointerEvent, RelatedEvent, DragEvent, ScrollEvent, KeyEvent,
                                      CharEvent, ChangeEvent, SubmitEvent, LifecycleEvent, TickEvent>;
    struct Event {
        EventKind kind;
        alib0::ecs::Entity target;
        double time;
        Modifiers mods;
        EventPayload payload;
    };
    using HookId = std::uint64_t;
    using Hook = std::move_only_function<EventResult(UIHandle, const Event&)>;
    struct EventDescriptor { std::string_view name; std::size_t payload; bool cancellable; };
    inline constexpr EventDescriptor event_descriptors[] = {
        {"click",0,true}, {"context-menu",0,true}, {"enter",1,false}, {"leave",1,false},
        {"drag",2,false}, {"scroll",3,true}, {"key",4,true}, {"char",5,true},
        {"focus",1,false}, {"blur",1,false}, {"change",6,false}, {"submit",7,false},
        {"mount",8,false}, {"unmount",8,false}, {"tick",9,false}
    };
    constexpr std::optional<EventKind> event_kind(std::string_view name) noexcept {
        for (std::size_t i = 0; i < std::size(event_descriptors); ++i)
            if (event_descriptors[i].name == name) return EventKind(i);
        return {};
    }

    /// 拖拽交互组件（支持指针捕获，即使鼠标移出旋转或裁剪区域仍持续收到回调）。
    struct CanContextMenu {
        std::move_only_function<void(layout::Point)> on_context_menu {};
    };

    struct DispatchResult {
        alib0::ecs::Entity entity {};
        bool consumed {};
    };

    struct CanDrag {
        std::move_only_function<void(alib0::ecs::Entity, layout::Point layer_pos, bool active, bool ended)> on_drag {};
        bool enabled { true };
        bool dragging { false };
    };

    /// 滚轮交互组件（返回 true 表示已消费并停止向上冒泡）。
    struct CanScroll {
        std::move_only_function<bool(alib0::ecs::Entity, float dx, float dy)> on_scroll {};
        bool enabled { true };
    };

    /// 键盘与字符输入组件（由 focused 实体沿 parent 向上冒泡；返回 true 表示消费）。
    struct CanKey {
        std::move_only_function<bool(alib0::ecs::Entity, Key key, Modifiers mods)> on_key {};
        std::move_only_function<bool(alib0::ecs::Entity, char32_t codepoint)> on_char {};
        bool enabled { true };
    };

    /// 焦点状态变化组件。
    struct CanFocus {
        std::move_only_function<void(alib0::ecs::Entity, bool focused)> on_focus {};
        bool enabled { true };
        bool focused { false };
    };

} // namespace aui0::ui
