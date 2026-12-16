#pragma once

#include "stroke_tape.h"

#include <alib0/error.h>
#include <ave0/image.h>

#include <string>

namespace lua_painter {

    struct ViewConfig {
        double duration_sec { 4.0 };
        bool pause_on_breakpoints { false };
        bool headless { false };
        bool breakpoints_only { false };
        int max_frames { 16 };
        std::string frames_dir { "lua_painter_frames" };
        std::string save_path { "lua_painter_frame.png" };
        ave0::strokes::Color bg_color { 10, 14, 28, 255 };
    };

    /// 无头模式回放：按断点或时间轴采样将每一步笔触后的画面导出为有序 PNG 序列
    [[nodiscard]] bool run_headless_view(
        const StrokeTape& tape,
        const ave0::CanvasConfig& canvas_cfg,
        const ave0::CanvasBounds& full_bounds,
        const ViewConfig& cfg,
        alib0::Reporter rep = alib0::Reporter::silent()
    );

    /// 交互式窗口回放（ave0 Vulkan + ImGui）：在指定时间轴内逐笔触播放，支持单步、时间轴拖拽、断点自动暂停与跳转
    [[nodiscard]] bool run_interactive_view(
        const StrokeTape& tape,
        const ave0::CanvasConfig& canvas_cfg,
        const ave0::CanvasBounds& full_bounds,
        const ViewConfig& cfg,
        alib0::Reporter rep = alib0::Reporter::silent()
    );

} // namespace lua_painter
