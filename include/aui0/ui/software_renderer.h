#pragma once

#include <aui0/ui/context.h>

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <span>
#include <vector>

namespace aui0::ui {

    /// 保留像素的 CPU RGBA8 软件渲染器（零 Vulkan 依赖，用于离屏缓存、单测与 headless 调试）。
    /// 仅清空 layout::damage() 区域并按序重放 layout::repaint()，严格遵守旋转 clip 与 mask 链。
    class SoftwareRenderer {
    public:
        explicit SoftwareRenderer(std::pmr::memory_resource* mr = std::pmr::get_default_resource());

        SoftwareRenderer(const SoftwareRenderer&) = delete;
        SoftwareRenderer& operator=(const SoftwareRenderer&) = delete;

        /// 先调用 ctx.update(viewport, ...)，再将脏区增量光栅化到内部 RGBA8 缓冲。
        /// 当缓冲尺寸、clear_color 或 debug 选项变化时，自动触发全量重绘（不强制重排）。
        bool render(Context& ctx, layout::Size viewport, Color clear_color = Color::transparent(),
                    DebugOptions debug = {}, bool force_full = false);

        [[nodiscard]] std::uint32_t width() const noexcept { return m_width; }
        [[nodiscard]] std::uint32_t height() const noexcept { return m_height; }
        [[nodiscard]] std::uint32_t stride_bytes() const noexcept { return m_width * 4u; }
        [[nodiscard]] bool empty() const noexcept { return m_width == 0 || m_height == 0 || m_pixels.empty(); }
        [[nodiscard]] std::span<const std::uint8_t> pixels() const noexcept { return m_pixels; }
        [[nodiscard]] std::size_t last_damage_count() const noexcept { return m_last_damage; }
        [[nodiscard]] std::size_t last_repainted_items() const noexcept { return m_last_items; }

    private:
        std::pmr::vector<std::uint8_t> m_pixels;
        std::uint32_t m_width { 0 }, m_height { 0 };
        Color m_last_clear { Color::transparent() };
        DebugOptions m_last_debug {};
        std::size_t m_last_damage { 0 }, m_last_items { 0 };
        bool m_has_frame { false };
    };

} // namespace aui0::ui
