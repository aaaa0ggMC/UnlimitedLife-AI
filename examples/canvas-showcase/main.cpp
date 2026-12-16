#include <ave0/image.h>
#include <alib0/extra/table.h>
#include <alib0/io.h>
#include <alib0/log.h>
#include <alib0/perf.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace ave0;
using namespace ave0::strokes;

namespace {

    /// 生成一张 64x64 程序化渐变棋盘贴图，用于展示 UV 映射、平铺与旋转变形
    [[nodiscard]] Pixels make_emblem_texture() {
        auto tex = Pixels::create(64, 64, 4);
        for (u32 y = 0; y < 64; ++y) {
            for (u32 x = 0; x < 64; ++x) {
                const bool checker = ((x / 8) + (y / 8)) % 2 == 0;
                const u8 r = static_cast<u8>(checker ? (180 + x) : (40 + y * 2));
                const u8 g = static_cast<u8>(checker ? (90 + y * 2) : (160 + x));
                const u8 b = static_cast<u8>(checker ? 245 : 220);
                // 留一圈亮白描边方便观察双线性旋转边缘
                if (x < 2 || x >= 62 || y < 2 || y >= 62) {
                    tex[x][y].set(255, 255, 255, 255);
                } else {
                    tex[x][y].set(r, g, b, 255);
                }
            }
        }
        return tex;
    }

} // namespace

int main(int argc, char** argv) {
    const std::string out_dir = (argc > 1 && argv[1][0] != '\0') ? std::string(argv[1]) : ".";
    const std::string full_path = out_dir + "/canvas_full.png";
    const std::string clip_path = out_dir + "/canvas_clip.png";

    Canvas canvas(CanvasConfig {
        .chunk_size = 128,
        .channels = 4,
        .fill_color = { 14, 18, 34, 255 }, // 深夜蓝背景
        .max_chunks = 512,
        .max_export_bytes = 128ULL * 1024ULL * 1024ULL
    });
    Painter painter(canvas);

    // 1. 跨正负象限铺设渐变夜空 [-380..+380] x [-240..+240]
    for (i32 y = -240; y <= 240; ++y) {
        const f32 t = static_cast<f32>(y + 240) / 480.0f;
        const u8 r = static_cast<u8>(14 + t * 28.0f);
        const u8 g = static_cast<u8>(18 + t * 22.0f);
        const u8 b = static_cast<u8>(42 + (1.0f - t) * 48.0f);
        (void)canvas.fill_rect(-380, y, 761, 1, r, g, b, 255);
    }

    // 2. 极光三次贝塞尔曲线（软圆 + Additive 发光叠加）
    painter.set_brush(Brush {
        .color = Color { 35, 220, 195, 28 },
        .radius = 24,
        .shape = BrushShape::SoftCircle,
        .blend = BlendMode::Additive,
        .hardness = 0.05f,
        .spacing = 6.0f
    });
    painter.cubic_bezier({ -350, -90 }, { -140, -210 }, { 120, -40 }, { 350, -160 });

    painter.set_brush(Brush {
        .color = Color { 140, 80, 255, 24 },
        .radius = 20,
        .shape = BrushShape::SoftCircle,
        .blend = BlendMode::Additive,
        .hardness = 0.05f,
        .spacing = 6.0f
    });
    painter.cubic_bezier({ -340, -50 }, { -80, -170 }, { 160, -200 }, { 350, -110 });

    // 3. 满月与柔和光晕（负象限左上角）
    painter.set_brush(Brush {
        .color = Color { 255, 235, 175, 110 },
        .radius = 78,
        .shape = BrushShape::SoftCircle,
        .blend = BlendMode::Additive,
        .hardness = 0.0f
    });
    painter.stamp(-240, -145);

    painter.set_brush(Brush {
        .color = Color { 255, 248, 220, 255 },
        .radius = 0,
        .blend = BlendMode::Replace
    });
    painter.circle(-240, -145, 34, true);

    // 4. 星空（确定性伪随机星点 + 少量菱形亮星）
    u32 rng = 0x12345678u;
    auto next_rng = [&]() -> u32 {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
    };
    for (int i = 0; i < 110; ++i) {
        const i32 sx = -365 + static_cast<i32>(next_rng() % 730u);
        const i32 sy = -225 + static_cast<i32>(next_rng() % 210u);
        const u8 bright = static_cast<u8>(150 + (next_rng() % 105u));
        const bool big = (i % 13 == 0);
        painter.set_brush(Brush {
            .color = Color { bright, bright, 255, 255 },
            .radius = big ? 3u : 0u,
            .shape = big ? BrushShape::Diamond : BrushShape::Circle,
            .blend = BlendMode::Additive
        });
        painter.stamp(sx, sy);
    }

    // 5. 远近两层山脉剪影（多边形扫描线填充）
    painter.set_brush(Brush { .color = Color { 28, 36, 68, 255 }, .blend = BlendMode::Replace });
    const ivec2 far_mountain[] {
        { -380, 240 }, { -380, 80 }, { -260, -10 }, { -140, 65 },
        { -20, -35 }, { 110, 55 }, { 230, -25 }, { 380, 70 }, { 380, 240 }
    };
    painter.polygon(far_mountain, true);

    painter.set_brush(Brush { .color = Color { 18, 24, 46, 255 }, .blend = BlendMode::Replace });
    const ivec2 near_mountain[] {
        { -380, 240 }, { -380, 145 }, { -210, 60 }, { -95, 130 },
        { 45, 75 }, { 190, 135 }, { 310, 65 }, { 380, 130 }, { 380, 240 }
    };
    painter.polygon(near_mountain, true);

    // 6. 中央菱形水晶：演示容差闭区域 flood_fill 与多色晶面
    painter.set_brush(Brush { .color = Color { 240, 250, 255, 255 }, .radius = 1, .shape = BrushShape::Circle });
    painter.line(0, -110, 70, -20);
    painter.line(70, -20, 0, 70);
    painter.line(0, 70, -70, -20);
    painter.line(-70, -20, 0, -110);
    painter.line(0, -110, 0, 70);
    painter.line(-70, -20, 70, -20);

    FillOptions facet_opts {};
    facet_opts.require_closed = true;
    facet_opts.tolerance = 80;
    const FillResult fill_tl = painter.flood_fill(-20, -45, Color { 80, 225, 255, 255 }, facet_opts);
    const FillResult fill_tr = painter.flood_fill( 20, -45, Color { 45, 155, 235, 255 }, facet_opts);
    const FillResult fill_bl = painter.flood_fill(-20,  10, Color { 125, 95, 250, 255 }, facet_opts);
    const FillResult fill_br = painter.flood_fill( 20,  10, Color { 75, 55, 195, 255 }, facet_opts);

    // 水晶外围柔和光晕
    painter.set_brush(Brush {
        .color = Color { 80, 210, 255, 85 },
        .radius = 75,
        .shape = BrushShape::SoftCircle,
        .blend = BlendMode::Additive,
        .hardness = 0.0f
    });
    painter.stamp(0, -20);

    // 7. UV 映射展示：旋转倾斜徽章（Bilinear） + 底部平铺纹样带（Repeat）
    const Pixels emblem = make_emblem_texture();
    painter.textured_quad(
        UvVertex { { 175.0f, -130.0f }, { 0.0f, 0.0f } },
        UvVertex { { 295.0f, -105.0f }, { 1.0f, 0.0f } },
        UvVertex { { 270.0f,   15.0f }, { 1.0f, 1.0f } },
        UvVertex { { 150.0f,  -10.0f }, { 0.0f, 1.0f } },
        emblem,
        SampleOptions { .filter = FilterMode::Bilinear, .blend = BlendMode::AlphaOver }
    );

    painter.blit_rect(
        -340, 175, 680, 40, emblem,
        { 0.0f, 0.0f }, { 12.0f, 1.0f },
        SampleOptions {
            .filter = FilterMode::Nearest,
            .wrap_u = WrapMode::Repeat,
            .wrap_v = WrapMode::Clamp,
            .blend = BlendMode::AlphaOver,
            .tint = Color { 190, 220, 255, 210 }
        }
    );

    // 8. 在远处 (+560, -20) 演示未封闭区域 Observer 缓存拦截，再画一个独立悬浮小徽章展示 Full vs Clip
    const FillResult open_try1 = painter.flood_fill(560, -20, Color { 60, 210, 255, 255 });
    const FillResult open_try2 = painter.flood_fill(560, -20, Color { 60, 210, 255, 255 });

    painter.set_brush(Brush { .color = Color { 255, 195, 60, 255 }, .radius = 0, .blend = BlendMode::Replace });
    painter.circle(560, -20, 48, true);
    painter.set_brush(Brush { .color = Color { 255, 90, 120, 255 }, .radius = 0, .blend = BlendMode::Replace });
    painter.ellipse(560, -20, 32, 16, true);

    // 9. 估算大小并分别保存 Full 与 Clip 两种 PNG
    const auto ext_full = canvas.estimate_extent(SaveOption::Full);
    const auto ext_clip = canvas.estimate_extent(SaveOption::Clip);
    const u64 bytes_full = canvas.estimate_size(SaveOption::Full);
    const u64 bytes_clip = canvas.estimate_size(SaveOption::Clip);

    const bool ok_full = canvas.save(
        alib0::load_entry(full_path, alib0::Reporter::silent()).open(alib0::OpenMode::Write),
        ImageFileFormat::Png,
        SaveOption::Full
    );
    const bool ok_clip = canvas.save(
        alib0::load_entry(clip_path, alib0::Reporter::silent()).open(alib0::OpenMode::Write),
        ImageFileFormat::Png,
        SaveOption::Clip
    );

    // 10. 输出诊断摘要表
    alib0::Table tbl(alib0::TableConfig::unicode_rounded());
    tbl[0][0] << "Metric";
    tbl[0][1] << "Value";
    tbl[1][0] << "Allocated Chunks (128x128)";
    tbl[1][1] << canvas.chunk_count();
    tbl[2][0] << "Occupied Pixels";
    tbl[2][1] << canvas.pixel_count();
    tbl[3][0] << "Observer Dirty Events";
    tbl[3][1] << painter.observed_dirty_events();
    tbl[4][0] << "Open FloodFill #1 / #2";
    tbl[4][1] << (open_try1.status == FillStatus::Unclosed ? "Unclosed" : "Err")
              << " / cache_hit=" << (open_try2.cache_hit ? "true" : "false");
    tbl[5][0] << "Closed Crystal Fill (4 facets)";
    tbl[5][1] << (fill_tl.pixels_filled + fill_tr.pixels_filled + fill_bl.pixels_filled + fill_br.pixels_filled) << " px";
    tbl[6][0] << "SaveOption::Full";
    tbl[6][1] << ext_full.width << "x" << ext_full.height << " (" << (bytes_full / 1024) << " KiB raw) -> " << full_path;
    tbl[7][0] << "SaveOption::Clip";
    tbl[7][1] << ext_clip.width << "x" << ext_clip.height << " (" << (bytes_clip / 1024) << " KiB raw) -> " << clip_path;

    std::printf("%s\n", tbl.str().c_str());
    return (ok_full && ok_clip) ? 0 : 1;
}
