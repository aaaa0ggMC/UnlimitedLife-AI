#pragma once

#include <aui0/layout.h>
#include <aui0/ui/types.h>

#include <cstdint>
#include <functional>
#include <vector>

namespace aui0::ui {

    class Context;

    /// 缓动曲线类型。
    enum class Ease : std::uint8_t {
        Linear,
        EaseIn,
        EaseOut,
        EaseInOut,
        CubicBezier,
    };

    /// 缓动函数配置（默认 cubic-bezier(0.16, 1, 0.3, 1)）。
    struct Easing {
        Ease kind { Ease::CubicBezier };
        float x1 { 0.16f }, y1 { 1.0f }, x2 { 0.30f }, y2 { 1.0f };

        static constexpr Easing linear() noexcept { return {Ease::Linear, 0.f, 0.f, 1.f, 1.f}; }
        static constexpr Easing ease_in() noexcept { return {Ease::EaseIn, 0.42f, 0.f, 1.f, 1.f}; }
        static constexpr Easing ease_out() noexcept { return {Ease::EaseOut, 0.f, 0.f, 0.58f, 1.f}; }
        static constexpr Easing ease_in_out() noexcept { return {Ease::EaseInOut, 0.42f, 0.f, 0.58f, 1.f}; }
        static constexpr Easing cubic_bezier(float cx1, float cy1, float cx2, float cy2) noexcept {
            return {Ease::CubicBezier, cx1, cy1, cx2, cy2};
        }

        /// 计算 t ∈ [0, 1] 对应的缓动进度（CubicBezier 允许适度 overshoot）。
        [[nodiscard]] float eval(float t) const noexcept;
        bool operator==(const Easing&) const = default;
    };

    /// 可插值的 UI 属性（Opacity/Offset/Scale/Rotation 仅触发 Commit，零重排）。
    enum class AnimProp : std::uint8_t {
        Opacity,
        OffsetX,
        OffsetY,
        ScaleX,
        ScaleY,
        Rotation,
        Width,
        Height,
        Background,
        BorderColor,
        TextColor,
        Custom,
    };

    /// 单条补间动画记录（纯数据，无虚函数）。
    struct Tween {
        AnimProp prop { AnimProp::Opacity };
        float from[4] {};
        float to[4] {};
        double duration { 0.2 };
        double delay { 0.0 };
        double elapsed { 0.0 };
        Easing easing {};
        bool use_current_as_from { false };
        bool started { false };
        bool loop { false };
        bool ping_pong { false };
        bool reverse { false };
        std::move_only_function<void(alib0::ecs::Entity, float)> on_update {};
        std::move_only_function<void(alib0::ecs::Entity)> on_complete {};
    };

    /// 动画状态 ECS 组件（仅在存在活跃补间时挂载，结束自动卸载，静止帧零开销）。
    struct Animator {
        double last_tick_sec { 0.0 };
        std::vector<Tween> tweens {};
    };

    using UINode = layout::UINode;

    /// 零虚函数补间动画调度接口（内部复用 Context::tick，与 CanTick 正交）。
    namespace anim {

        void to(
            Context& ctx, UINode* node, AnimProp prop, float target, double duration,
            Easing easing = {}, double delay = 0.0,
            std::move_only_function<void(alib0::ecs::Entity)> on_complete = {}
        );

        void from_to(
            Context& ctx, UINode* node, AnimProp prop, float from, float to, double duration,
            Easing easing = {}, double delay = 0.0, bool loop = false, bool ping_pong = false,
            std::move_only_function<void(alib0::ecs::Entity)> on_complete = {}
        );

        void color_to(
            Context& ctx, UINode* node, AnimProp prop, Color target, double duration,
            Easing easing = {}, double delay = 0.0,
            std::move_only_function<void(alib0::ecs::Entity)> on_complete = {}
        );

        void color_from_to(
            Context& ctx, UINode* node, AnimProp prop, Color from, Color to, double duration,
            Easing easing = {}, double delay = 0.0, bool loop = false, bool ping_pong = false,
            std::move_only_function<void(alib0::ecs::Entity)> on_complete = {}
        );

        /// 泛化自定义补间：引擎统一管 delay/duration/Easing/loop/ping_pong 与结束自动卸载，
        /// 回调收到缓动后的进度 t（支持驱动任意自定义组件字段、shader 参数或 Lua 变量）。
        void custom(
            Context& ctx, UINode* node, double duration, Easing easing,
            std::move_only_function<void(alib0::ecs::Entity, float eased_t)> on_update,
            double delay = 0.0, bool loop = false, bool ping_pong = false,
            std::move_only_function<void(alib0::ecs::Entity)> on_complete = {}
        );

        void stop(Context& ctx, UINode* node);
        void stop_prop(Context& ctx, UINode* node, AnimProp prop);
        [[nodiscard]] bool is_running(const Context& ctx, UINode* node) noexcept;

    } // namespace anim

} // namespace aui0::ui
