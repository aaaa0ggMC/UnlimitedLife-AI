#include <aui0/render/shaders.h>

namespace aui0::render {
namespace {
    // C++26 #embed 直接内嵌全部 AUI0 SPIR-V 着色器，桌面与 Android 零外部文件路径依赖
    alignas(4) constexpr unsigned char kFullscreenVert[] = {
        #embed "../../assets/aui0/shaders/ui-fullscreen-vert.spv"
    };
    alignas(4) constexpr unsigned char kCompositeFrag[] = {
        #embed "../../assets/aui0/shaders/ui-composite-frag.spv"
    };
    alignas(4) constexpr unsigned char kTransitionFrag[] = {
        #embed "../../assets/aui0/shaders/ui-transition-frag.spv"
    };
    alignas(4) constexpr unsigned char kRectVert[] = {
        #embed "../../assets/aui0/shaders/ui-rect-vert.spv"
    };
    alignas(4) constexpr unsigned char kRectFrag[] = {
        #embed "../../assets/aui0/shaders/ui-rect-frag.spv"
    };
    alignas(4) constexpr unsigned char kPolyVert[] = {
        #embed "../../assets/aui0/shaders/ui-poly-vert.spv"
    };
    alignas(4) constexpr unsigned char kPolyFrag[] = {
        #embed "../../assets/aui0/shaders/ui-poly-frag.spv"
    };
    alignas(4) constexpr unsigned char kTextVert[] = {
        #embed "../../assets/aui0/shaders/ui-text-vert.spv"
    };
    alignas(4) constexpr unsigned char kTextAtlasFrag[] = {
        #embed "../../assets/aui0/shaders/ui-text-atlas-frag.spv"
    };
    alignas(4) constexpr unsigned char kTextSdfFrag[] = {
        #embed "../../assets/aui0/shaders/ui-text-sdf-frag.spv"
    };
    alignas(4) constexpr unsigned char kTextCurveFrag[] = {
        #embed "../../assets/aui0/shaders/ui-text-curve-frag.spv"
    };

    [[nodiscard]] constexpr std::span<const std::byte> bytes(std::span<const unsigned char> raw) noexcept {
        return std::as_bytes(raw);
    }
} // namespace

    std::span<const std::byte> fullscreen_vert_spv() noexcept { return bytes(kFullscreenVert); }
    std::span<const std::byte> composite_frag_spv() noexcept { return bytes(kCompositeFrag); }
    std::span<const std::byte> transition_frag_spv() noexcept { return bytes(kTransitionFrag); }
    std::span<const std::byte> rect_vert_spv() noexcept { return bytes(kRectVert); }
    std::span<const std::byte> rect_frag_spv() noexcept { return bytes(kRectFrag); }
    std::span<const std::byte> poly_vert_spv() noexcept { return bytes(kPolyVert); }
    std::span<const std::byte> poly_frag_spv() noexcept { return bytes(kPolyFrag); }
    std::span<const std::byte> text_vert_spv() noexcept { return bytes(kTextVert); }

    std::span<const std::byte> text_frag_spv(ave0::GlyphBackendKind kind) noexcept {
        switch (kind) {
        case ave0::GlyphBackendKind::BitmapAtlas:     return bytes(kTextAtlasFrag);
        case ave0::GlyphBackendKind::FreeTypeSdf:
        case ave0::GlyphBackendKind::FastEdtSdf:      return bytes(kTextSdfFrag);
        case ave0::GlyphBackendKind::GpuVectorCurves: return bytes(kTextCurveFrag);
        }
        return bytes(kTextSdfFrag);
    }

} // namespace aui0::render
