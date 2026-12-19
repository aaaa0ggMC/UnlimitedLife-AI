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

        Color axis_x { Color::hex(0xef5350) };
        Color axis_y { Color::hex(0x4caf50) };
        Color axis_z { Color::hex(0x42a5f5) };
        Color axis_w { Color::hex(0xab47bc) };
        Color drag_fill { Color::rgba(59, 130, 246, 46) };
        Color control_border_hover { Color::hex(0x4f74a8) };

        bool operator==(const Theme&) const = default;

        static constexpr Theme dark() noexcept { return Theme{}; }
        static constexpr Theme slate() noexcept {
            Theme t;
            t.surface = Color::hex(0x191a1d);
            t.card = Color::hex(0x222428);
            t.card_border = Color::hex(0x35383e);
            t.control = Color::hex(0x303238);
            t.control_hover = Color::hex(0x393d44);
            t.control_active = Color::hex(0x27292e);
            t.control_border = Color::hex(0x43464d);
            t.control_border_hover = Color::hex(0x626975);
            t.track = Color::hex(0x1d1f23);
            t.separator = t.card_border;
            t.text_muted = Color::hex(0xa3a7b0);
            t.focus_ring = t.primary_hover;
            return t;
        }
        static constexpr Theme light() noexcept {
            Theme t;
            t.surface = Color::hex(0xf5f7fa);
            t.card = t.track = Color::white();
            t.separator = t.card_border = Color::hex(0xdfe5ee);
            t.control = Color::hex(0xeef2f7);
            t.control_hover = Color::hex(0xe1ebfb);
            t.control_active = Color::hex(0xd4e3fa);
            t.control_border = Color::hex(0xc4cedb);
            t.control_border_hover = Color::hex(0x799aca);
            t.text = Color::hex(0x192339);
            t.text_muted = Color::hex(0x52627a);
            t.text_disabled = Color::hex(0x8995a8);
            t.accent = Color::hex(0x087e80);
            t.gold = Color::hex(0x996300);
            t.success = Color::hex(0x168454);
            t.focus_ring = t.primary_active;
            return t;
        }
    };

} // namespace aui0::ui
