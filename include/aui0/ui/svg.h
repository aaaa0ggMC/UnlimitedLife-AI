#pragma once

#include <aui0/ui/canvas.h>

#include <string_view>

namespace aui0::ui {

    /// SVG 图标解析与描边参数（零外部依赖、零虚函数，输出到纯数据 VectorCanvas）。
    struct SvgIconOptions {
        float view_x { 0.0f }, view_y { 0.0f };
        float view_w { 24.0f }, view_h { 24.0f };
        Color color { Color::white() };
        float stroke_width { 1.7f }; ///< 相对 viewBox 坐标系的线宽（由渲染或像素尺寸换算）
        float target_size { 0.0f };  ///< > 0 时将 stroke_width 按 target_size / max(view_w, view_h) 折算为像素
        bool round_caps { true };    ///< 在折线端点与极短路径（如 h.1）补圆点端帽
        bool filled { false };       ///< true 时尝试填充闭合多边形（当前优先支持简单描边图标）
    };

    namespace svg {

        /// 解析标准 SVG path `d` 属性（支持 M/L/H/V/Q/T/C/S/A/Z 及小写相对命令）并追加到 canvas。
        /// 所有坐标按 viewBox 归一化到 [0, 1]（CanvasCmd::normalized = true），随节点尺寸自适应。
        void append_path(VectorCanvas& canvas, std::string_view d, const SvgIconOptions& opts = {});

        /// 便捷函数：由单个 `d` 字符串生成 VectorCanvas。
        [[nodiscard]] VectorCanvas from_path(std::string_view d, const SvgIconOptions& opts = {});

        /// 解析轻量内联 `<svg viewBox="...">...</svg>`（支持 path/rect/circle/ellipse/line/polyline/polygon）。
        /// `currentColor` 或未显式指定颜色的描边自动采用 `current_color`。
        [[nodiscard]] VectorCanvas from_svg(
            std::string_view svg_xml,
            Color current_color = Color::white(),
            float target_size = 0.0f
        );

    } // namespace svg

} // namespace aui0::ui
