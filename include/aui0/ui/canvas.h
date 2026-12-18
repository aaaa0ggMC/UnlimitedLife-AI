#pragma once

#include <aui0/layout.h>
#include <aui0/ui/types.h>

#include <cstdint>
#include <vector>

namespace aui0::ui {

    /// 2D 矢量绘图指令类型（纯数据 ECS 组件，零虚函数，由后端统一三角形管线渲染）。
    enum class CanvasCmdKind : std::uint8_t {
        Line,     ///< 两点或多点成对线段（points[0]->points[1], points[2]->points[3], ...）
        Polyline, ///< 连续折线（points[0]->points[1]->...）
        Area,     ///< 折线下方垂直渐变填充区域（顶部 color，底边 baseline_y 处 color_bottom）
        Circle,   ///< 圆点（points[0] 为圆心，width 为像素半径，可选 stroke/stroke_width 描边）
    };

    /// 单条 2D 矢量绘制指令。
    struct CanvasCmd {
        CanvasCmdKind kind { CanvasCmdKind::Line };
        std::vector<layout::Point> points {};
        Color color { Color::white() };
        Color color_bottom { Color::transparent() }; ///< Area 底边渐变色
        float width { 1.5f };        ///< 线宽（px）或 Circle 半径（px）
        float dash { 0.0f };         ///< > 0 时按等长虚线绘制（px）
        float baseline_y { 1.0f };   ///< Area 底边 Y（normalized=true 时为 [0,1]，否则为像素）
        Color stroke { Color::transparent() }; ///< Circle 可选外描边色
        float stroke_width { 0.0f }; ///< Circle 可选外描边宽（px）
        bool normalized { true };    ///< true 表示 points/baseline_y 为 [0,1] 相对内容区比例，false 为局部像素
    };

    /// 可挂载在任意 UI 节点上的轻量 2D 矢量画布组件（用于 Sparkline、时序面积图、仪表盘等）。
    /// 修改后请调用 Context::invalidate_paint(node) 触发增量重绘。
    struct VectorCanvas {
        std::vector<CanvasCmd> commands {};
    };

} // namespace aui0::ui
