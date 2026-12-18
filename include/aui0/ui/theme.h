#pragma once

#include <aui0/ui/types.h>

namespace aui0::ui {

    /// 统一视觉主题令牌（默认暗色石板蓝，与 AVE0 / experimental 风格一致）。
    struct Theme {
        Color surface       { Color::hex(0x0d1526) };
        Color card          { Color::hex(0x162238) };
        Color card_border   { Color::hex(0x2d4261) };
        Color control       { Color::hex(0x213654) };
        Color control_hover { Color::hex(0x2b476e) };
        Color control_active{ Color::hex(0x182942) };
        Color control_border{ Color::hex(0x3a5880) };

        Color primary       { Color::hex(0x3b82f6) };
        Color primary_hover { Color::hex(0x60a5fa) };
        Color primary_active{ Color::hex(0x2563eb) };

        Color danger        { Color::hex(0xdc3545) };
        Color danger_hover  { Color::hex(0xef5360) };
        Color danger_active { Color::hex(0xb52533) };

        Color accent        { Color::hex(0x5eead4) };
        Color gold          { Color::hex(0xfbbf24) };
        Color success       { Color::hex(0x34d399) };

        Color text          { Color::hex(0xf1f5f9) };
        Color text_muted    { Color::hex(0x94a3b8) };
        Color text_disabled { Color::hex(0x64748b) };
        Color focus_ring    { Color::hex(0xfbbf24) };
        Color separator     { Color::hex(0x263854) };
        Color track         { Color::hex(0x0f1a2e) };

        float radius_sm     { 6.0f };
        float radius_md     { 8.0f };
        float radius_lg     { 12.0f };

        float scale_title   { 3.0f };  // 24px
        float scale_heading { 2.25f }; // 18px
        float scale_body    { 1.875f };// 15px
        float scale_small   { 1.625f };// 13px

        bool operator==(const Theme&) const = default;

        static constexpr Theme dark() noexcept { return Theme{}; }
    };

} // namespace aui0::ui
