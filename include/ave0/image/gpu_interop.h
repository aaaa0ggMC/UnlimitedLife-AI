#pragma once

#include <ave0/image/canvas.h>
#include <ave0/image/strokes.h>
#include <ave0/render/image.h>
#include <ave0/types.h>

namespace ave0 {

    /// 将 GPU Image 回读并直接贴图到 CPU 无限画布 `Canvas` 的任意正负坐标
    bool blit_image_to_canvas(
        const Image& image,
        const UploadContext& upload,
        Canvas& dst,
        i32 dst_x,
        i32 dst_y,
        bool skip_transparent = false,
        Reporter rep = Reporter::silent()
    );

    /// 将 GPU Image 回读后通过 `strokes::Painter` 做 UV 缩放/裁剪/平铺/混合绘制到 Canvas
    bool draw_image_to_painter(
        const Image& image,
        const UploadContext& upload,
        strokes::Painter& painter,
        i32 dst_x,
        i32 dst_y,
        u32 dst_w,
        u32 dst_h,
        const strokes::SampleOptions& opts = strokes::SampleOptions{},
        vec2 uv_min = { 0.0f, 0.0f },
        vec2 uv_max = { 1.0f, 1.0f },
        Reporter rep = Reporter::silent()
    );

    /// 将 GPU Image 回读后通过 `strokes::Painter` 做任意四边形 UV 变形映射（旋转/梯形/错切）绘制到 Canvas
    bool draw_image_quad_to_painter(
        const Image& image,
        const UploadContext& upload,
        strokes::Painter& painter,
        strokes::UvVertex v0,
        strokes::UvVertex v1,
        strokes::UvVertex v2,
        strokes::UvVertex v3,
        const strokes::SampleOptions& opts = strokes::SampleOptions{},
        Reporter rep = Reporter::silent()
    );

} // namespace ave0
