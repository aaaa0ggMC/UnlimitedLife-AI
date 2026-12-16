#pragma once

#include "renderer_backend.h"

#include <alib0/ecs.h>
#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace text_playground {

    enum class SceneCaseId : ave0::u8 {
        StaticShowcase = 0,
        ScrollingLongText,
        RandomDynamicStream,
        ZoomSizeChurn,
        DenseHudEntities,
        Count
    };

    struct SceneCaseInfo {
        SceneCaseId id;
        std::string_view key;
        std::string_view title;
        std::string_view description;
    };

    /// ECS 组件：实体可读标签
    struct TextTag {
        std::string name {};
    };

    /// ECS 组件：2D 空间位置、旋转角与波浪形态
    struct TextTransform {
        glm::vec2 pos { 0.0f, 0.0f };
        glm::vec2 velocity { 0.0f, 0.0f };
        glm::vec2 base_pos { 0.0f, 0.0f };
        ave0::f32 rotation_rad { 0.0f };
        ave0::f32 wave_amp_px { 0.0f };
        ave0::f32 wave_phase { 0.0f };
    };

    /// ECS 组件：文本内容与样式
    struct TextContent {
        std::string text {};
        ave0::f32 font_size_px { 32.0f };
        std::array<ave0::f32, 4> color { 0.94f, 0.96f, 0.98f, 1.0f };
        bool visible { true };
        bool rich_per_char { false };
    };

    /// ECS 组件：动态行为（滚动 / 字号呼吸 / 随机内容流）
    struct TextAnimation {
        bool scroll_vertical { false };
        ave0::f32 scroll_speed { 48.0f };
        ave0::f32 scroll_wrap_height { 1200.0f };

        bool size_pulse { false };
        ave0::f32 min_size_px { 14.0f };
        ave0::f32 max_size_px { 64.0f };
        ave0::f32 pulse_hz { 0.6f };
        ave0::f32 phase { 0.0f };

        bool random_stream { false };
        ave0::f32 update_hz { 20.0f };
        ave0::f64 accum_sec { 0.0 };
        ave0::u32 stream_chars { 42 };
        ave0::u64 rng_state { 0x9E3779B97F4A7C15ULL };
        bool jitter_pos { false };
        bool orbit_motion { false };
        ave0::f32 orbit_radius { 0.0f };
        ave0::f32 orbit_speed { 0.0f };
        ave0::f32 spin_speed { 0.0f };
        ave0::f32 wave_amp_px { 0.0f };
    };

    /// 预置文本模板（解决 Linux ImGui 无法直接调用系统中文输入法时的编辑需求）
    struct TextPresetSnippet {
        std::string_view label;
        std::string_view content;
    };

    /// 基于 alib0::ecs 的多场景文本试验场
    class TextScene {
    public:
        TextScene() = default;

        [[nodiscard]] static auto all_cases() noexcept -> std::span<const SceneCaseInfo>;
        [[nodiscard]] static auto preset_snippets() noexcept -> std::span<const TextPresetSnippet>;

        auto load_case(SceneCaseId id, ave0::f32 origin_x = 430.0f) -> void;
        auto update(double dt_sec, double elapsed_sec) -> void;
        auto collect_draw_items(
            std::vector<TextDrawItem>& out,
            ave0::f32 global_font_scale = 1.0f
        ) -> void;

        auto add_entity(
            std::string name,
            std::string text,
            glm::vec2 pos,
            ave0::f32 font_size_px,
            std::array<ave0::f32, 4> color = { 0.94f, 0.96f, 0.98f, 1.0f },
            TextAnimation anim = {},
            ave0::f32 rotation_rad = 0.0f
        ) -> alib0::ecs::Entity;

        auto remove_entity(alib0::ecs::Entity e) -> void;
        auto clear() -> void;

        [[nodiscard]] auto current_case() const noexcept -> SceneCaseId { return m_current_case; }
        [[nodiscard]] auto entity_manager() noexcept -> alib0::ecs::EntityManager& { return m_em; }
        [[nodiscard]] auto entity_manager() const noexcept -> const alib0::ecs::EntityManager& { return m_em; }
        [[nodiscard]] auto entity_count() const noexcept -> std::size_t { return m_entities.size(); }
        [[nodiscard]] auto entities() const noexcept -> const std::vector<alib0::ecs::Entity>& { return m_entities; }

        /// 全局动画倍速（支持暂停 = 0.0）
        ave0::f32 anim_speed { 1.0f };
        /// Case 3 全局随机流刷新率覆写（Hz，> 0 时生效）
        ave0::f32 stream_rate_hz { 20.0f };

    private:
        [[nodiscard]] static auto generate_random_text(ave0::u64& rng_state, ave0::u32 chars) -> std::string;

        alib0::ecs::EntityManager m_em {};
        std::vector<alib0::ecs::Entity> m_entities {};
        SceneCaseId m_current_case { SceneCaseId::StaticShowcase };
        ave0::f32 m_origin_x { 430.0f };
    };

} // namespace text_playground
