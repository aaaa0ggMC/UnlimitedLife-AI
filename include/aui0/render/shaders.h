#pragma once

#include <ave0/text/types.h>

#include <cstddef>
#include <span>

namespace aui0::render {

    /// C++26 #embed 内嵌的 AUI0 SPIR-V 字节流（零外部文件路径依赖，桌面与 Android 通用）。
    [[nodiscard]] std::span<const std::byte> fullscreen_vert_spv() noexcept;
    [[nodiscard]] std::span<const std::byte> composite_frag_spv() noexcept;
    [[nodiscard]] std::span<const std::byte> transition_frag_spv() noexcept;
    [[nodiscard]] std::span<const std::byte> rect_vert_spv() noexcept;
    [[nodiscard]] std::span<const std::byte> rect_frag_spv() noexcept;
    [[nodiscard]] std::span<const std::byte> poly_vert_spv() noexcept;
    [[nodiscard]] std::span<const std::byte> poly_frag_spv() noexcept;
    [[nodiscard]] std::span<const std::byte> text_vert_spv() noexcept;
    [[nodiscard]] std::span<const std::byte> text_frag_spv(ave0::GlyphBackendKind kind) noexcept;

} // namespace aui0::render
