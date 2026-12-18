#include <aui0/ui.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace {
    using namespace aui0::layout;
    using namespace aui0::ui;
    using alib0::ecs::Entity;
    using L = Length;

    TEST(Aui0UI, MeasureTextAndWrapping) {
        EXPECT_EQ(measure_text("", 1, 1, true, 16), Size{});
        EXPECT_EQ(measure_text("abc", 1, 1, false, 16), (Size{24, 8}));
        EXPECT_EQ(measure_text("ab\nc\n", 1, 1, true, 0), (Size{16, 24}));
        EXPECT_EQ(measure_text("ab cd", 1, 1, true, 32), (Size{16, 16}));
        EXPECT_EQ(measure_text("abcde", 1, 1, true, 16), (Size{16, 24}));
        EXPECT_EQ(measure_text("abc", 2, 1.25f, true, 32), (Size{32, 40}));
        EXPECT_EQ(measure_text("a", 1, -1, true, 1), (Size{8, 8}));
        EXPECT_EQ(measure_text("a", std::numeric_limits<float>::infinity(), 1, false, 0), Size{});
        EXPECT_EQ(builtin_glyph_row('F', 1), 0x40);
        EXPECT_EQ(builtin_glyph_row('\t', 0), 0x7e);
        EXPECT_EQ(builtin_glyph_row('A', -1), 0);
        EXPECT_EQ(builtin_glyph_row('A', 8), 0);
    }

    TEST(Aui0UI, ContextUIRectSyncAndCascadeDestroy) {
        Context ctx(nullptr);
        auto* panel = ctx.create_panel(ctx.root(), {.width = L::px(60), .height = L::px(30), .rotation = 30});
        auto* text = ctx.create_text(panel, "Hi", {.rotation = -15});
        ASSERT_NE(text, nullptr);
        ASSERT_TRUE(ctx.update({100, 80}));
        for (auto* n : {ctx.root(), panel, text}) {
            ASSERT_NE(ctx.get<UIRect>(n), nullptr);
            EXPECT_EQ(ctx.get<UIRect>(n)->rect, ctx.layout().bounds(n));
        }
        const auto a = panel->data.get_entity(), b = text->data.get_entity();
        ASSERT_TRUE(ctx.remove(panel));
        EXPECT_FALSE(ctx.ecs().is_valid(a));
        EXPECT_FALSE(ctx.ecs().is_valid(b));
        EXPECT_EQ(ctx.layout().node_count(), 1u);
        EXPECT_NE(ctx.create_text(ctx.root(), "remaining"), nullptr);
    }

    TEST(Aui0UI, TextReflowOnSetText) {
        Context ctx;
        ASSERT_TRUE(ctx.set_style(ctx.root(), {.mode = Mode::Column}));
        auto* text = ctx.create_text(ctx.root(), "x");
        auto* sibling = ctx.create(ctx.root(), {.height = L::px(8)});
        ASSERT_NE(sibling, nullptr);
        constexpr Size viewport{32, 100};
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(sibling->box.y, 20);
        ASSERT_TRUE(ctx.set_text(text, "abcde"));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(sibling->box.y, 60);
        ASSERT_TRUE(ctx.set_text(text, "abcde"));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(ctx.layout().stats().measured, 0u);
        EXPECT_TRUE(ctx.layout().damage().empty());
        ASSERT_TRUE(ctx.set_text(text, "a"));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(sibling->box.y, 20);
        auto props = *ctx.get<Text>(text);
        props.align = TextAlign::End;
        ASSERT_TRUE(ctx.set_text_props(text, props));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(ctx.layout().stats().measured, 0u);
        EXPECT_FALSE(ctx.layout().damage().empty());
        props.scale = 1;
        ASSERT_TRUE(ctx.set_text_props(text, props));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(sibling->box.y, 10);
    }

    TEST(Aui0UI, CustomTextMeasurerAndSwap) {
        Context ctx;
        ctx.set_style(ctx.root(), {.mode = Mode::Column, .align = Align::Start});
        auto* text = ctx.create_text(ctx.root(), "abc", {}, {.scale = 1, .line_height = 1});
        constexpr Size viewport{200, 100};
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(text->box, (Rect{0, 0, 24, 8}));
        int calls = 0;
        ctx.set_text_measurer({&calls, [](void* data, const Text& t, float width) noexcept {
            ++*static_cast<int*>(data);
            return Size{std::min(width, 15.f * t.content.size()), 19};
        }});
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_GT(calls, 0);
        EXPECT_EQ(text->box, (Rect{0, 0, 45, 19}));
        ctx.set_text_measurer({});
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_GT(ctx.layout().stats().measured, 0u);
        EXPECT_EQ(text->box, (Rect{0, 0, 24, 8}));
    }

    TEST(Aui0UI, InvalidateRectSubRegionAndRotated) {
        for (float angle : {0.f, 30.f}) {
            Context ctx;
            constexpr Size viewport{320, 240};
            auto* text = ctx.create_text(ctx.root(), "region", {.width = L::px(120), .height = L::px(48),
                                                              .x = 90, .y = 90, .rotation = angle});
            ASSERT_TRUE(ctx.update(viewport));
            ASSERT_TRUE(ctx.invalidate_rect(text, {4, 2, 2, 10}));
            ASSERT_TRUE(ctx.update(viewport));
            const auto stats = ctx.layout().stats();
            EXPECT_EQ(stats.measured, 0u);
            EXPECT_EQ(stats.arranged, 0u);
            EXPECT_EQ(stats.committed, 0u);
            ASSERT_EQ(ctx.layout().damage().size(), 1u);
            const auto d = ctx.layout().damage().front();
            EXPECT_LT(d.width * d.height, text->box.width * text->box.height / 40);
            const auto center = text->world.map({5, 7});
            // Damage expands to whole pixels after clipping.
            EXPECT_NEAR(d.x + d.width / 2, center.x, .5f);
            EXPECT_NEAR(d.y + d.height / 2, center.y, .5f);
            ASSERT_TRUE(ctx.invalidate_rect(text, {-100, -100, 400, 400}));
            ASSERT_TRUE(ctx.update(viewport));
            ASSERT_EQ(ctx.layout().damage().size(), 1u);
            const auto clipped = ctx.layout().damage().front();
            const auto clip = text->clip;
            EXPECT_EQ(clipped.x, std::floor(clip.x));
            EXPECT_EQ(clipped.y, std::floor(clip.y));
            EXPECT_EQ(clipped.x + clipped.width, std::ceil(clip.x + clip.width));
            EXPECT_EQ(clipped.y + clipped.height, std::ceil(clip.y + clip.height));
        }
    }

    TEST(Aui0UI, CanTickScheduleAndSelfRemoval) {
        Context ctx;
        auto* frame = ctx.create(ctx.root());
        auto* timer = ctx.create(ctx.root());
        std::vector<double> frames, ticks;
        ctx.attach<CanTick>(frame, CanTick{.on_tick = [&](Entity, double dt) {
            frames.push_back(dt);
            return frames.size() < 2;
        }});
        ctx.attach<CanTick>(timer, CanTick{.interval_sec = .5, .on_tick = [&](Entity, double dt) {
            ticks.push_back(dt);
            return true;
        }});
        EXPECT_EQ(ctx.tick(1), (TickSchedule{1.5, true}));
        EXPECT_TRUE(ticks.empty());
        EXPECT_EQ(ctx.tick(1.5), (TickSchedule{2, false}));
        EXPECT_EQ(ctx.get<CanTick>(frame), nullptr);
        EXPECT_EQ(frames, (std::vector<double>{0, .5}));
        EXPECT_EQ(ctx.tick(100.25), (TickSchedule{100.5, false}));
        EXPECT_EQ(ticks, (std::vector<double>{.5, 98.75}));
        auto* self = ctx.create(ctx.root());
        const auto id = self->data.get_entity();
        ctx.attach<CanTick>(self, CanTick{.on_tick = [&](Entity, double) {
            EXPECT_TRUE(ctx.remove(self));
            ctx.attach<CanTick>(frame, CanTick{.on_tick = [](Entity, double) { return false; }});
            return false;
        }});
        EXPECT_TRUE(ctx.tick(100.3).wants_frame);
        EXPECT_FALSE(ctx.ecs().is_valid(id));
        EXPECT_FALSE(ctx.tick(100.4).wants_frame);
    }

    TEST(Aui0UI, CanTabNavigationOrder) {
        Context ctx;
        auto add = [&](float x, float y, int order = 0, bool enabled = true) {
            auto* n = ctx.create(ctx.root(), {.width = L::px(8), .height = L::px(8), .x = x, .y = y});
            ctx.attach<CanTab>(n, CanTab{order, enabled});
            return n->data.get_entity();
        };
        const auto right = add(30, 10), left = add(10, 10.5f);
        const auto bottom = add(5, 30), priority = add(40, 50, -1);
        add(0, 0, -2, false);
        EXPECT_EQ(ctx.next_tab(), Entity::null());
        ASSERT_TRUE(ctx.update({64, 64}));
        const std::array order{priority, left, right, bottom};
        EXPECT_EQ(ctx.next_tab(), order.front());
        EXPECT_EQ(ctx.next_tab({}, true), order.back());
        for (std::size_t i = 0; i < order.size(); ++i) {
            auto next = order[(i + 1) % order.size()];
            EXPECT_EQ(ctx.next_tab(order[i]), next);
            EXPECT_EQ(ctx.next_tab(next, true), order[i]);
        }
        EXPECT_EQ(ctx.next_tab(priority, false, 0), right);
    }

    TEST(Aui0UI, SoftwareRendererTextAndDebugBorders) {
        Context ctx;
        SoftwareRenderer renderer(nullptr);
        constexpr Size viewport{96, 80};
        Style style{.width = L::px(36), .height = L::px(24), .x = 30, .y = 28, .rotation = 33};
        auto* panel = ctx.create_panel(ctx.root(), style);
        auto* text = ctx.create_text(panel, "MMMMM", {.width = L::px(80), .height = L::px(24),
                                                     .x = -10, .rotation = -12});
        ASSERT_NE(text, nullptr);
        DebugOptions debug;
        auto check = [&](Color clear = Color::transparent()) {
            ASSERT_TRUE(renderer.render(ctx, viewport, clear, debug));
            const std::vector incremental(renderer.pixels().begin(), renderer.pixels().end());
            ASSERT_TRUE(renderer.render(ctx, viewport, clear, debug, true));
            EXPECT_TRUE(std::ranges::equal(incremental, renderer.pixels()));
        };
        check();
        ASSERT_FALSE(renderer.empty());
        const std::vector original(renderer.pixels().begin(), renderer.pixels().end());
        int lit = 0;
        for (unsigned y = 0; y < renderer.height(); ++y) {
            for (unsigned x = 0; x < renderer.width(); ++x) {
                if (!original[y * renderer.stride_bytes() + x * 4 + 3]) continue;
                ++lit;
                const auto q = panel->world.unmap({x + .5f, y + .5f});
                EXPECT_GE(q.x, 0);
                EXPECT_GE(q.y, 0);
                EXPECT_LT(q.x, 36);
                EXPECT_LT(q.y, 24);
            }
        }
        EXPECT_GT(lit, 0);
        debug.show_borders = true;
        check();
        EXPECT_EQ(renderer.pixels()[3], debug.container_color.a);
        debug.show_borders = false;
        check();
        EXPECT_TRUE(std::ranges::equal(original, renderer.pixels()));
        ASSERT_TRUE(ctx.set_text(text, "ABC"));
        check();
        style.x += 7;
        style.rotation = -20;
        ASSERT_TRUE(ctx.set_style(panel, style));
        check();
        ASSERT_TRUE(ctx.set_visual(panel, {.background = Color::rgba(50, 100, 150, 120),
                                           .border = Color::white(), .border_width = 2, .radius = 5}));
        check();
        check(Color::black());
        debug.show_damage = true;
        check();
        EXPECT_EQ(renderer.pixels()[3], debug.damage_color.a);
        debug.show_damage = false;
        check();
        EXPECT_EQ(renderer.pixels()[3], 0);
    }

    TEST(Aui0UI, CanClickAndCanHoverDispatch) {
        Context ctx;
        constexpr Size viewport{100, 100};
        auto* panel = ctx.create_panel(ctx.root(), {.width = L::px(40), .height = L::px(20),
                                                     .x = 30, .y = 40, .rotation = 45});
        auto* text = ctx.create_text(panel, "click", {.width = L::px(80), .height = L::px(20)});
        ASSERT_NE(text, nullptr);
        const auto entity = text->data.get_entity();
        int clicks = 0;
        std::vector<bool> events;
        ctx.attach<CanClick>(text, CanClick{.on_click = [&](Entity e, Point) {
            EXPECT_EQ(e, entity);
            ++clicks;
        }});
        ctx.attach<CanHover>(text, CanHover{.on_hover = [&](Entity e, bool value) {
            EXPECT_EQ(e, entity);
            events.push_back(value);
        }});
        ASSERT_TRUE(ctx.update(viewport));
        const auto center = panel->world.map({20, 10});
        const auto clipped = panel->world.map({45, 10});
        EXPECT_TRUE(ctx.dispatch_click(center));
        EXPECT_FALSE(ctx.dispatch_click({1, 1}));
        EXPECT_FALSE(ctx.dispatch_click(clipped));
        auto* overlay = ctx.create_panel(ctx.root());
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_FALSE(ctx.dispatch_click(center));
        EXPECT_EQ(clicks, 1);
        ASSERT_TRUE(ctx.remove(overlay));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(ctx.dispatch_pointer_move(center), entity);
        EXPECT_TRUE(ctx.get<CanHover>(text)->hovered);
        EXPECT_EQ(ctx.dispatch_pointer_move(panel->world.map({21, 10})), entity);
        EXPECT_EQ(ctx.dispatch_pointer_move(clipped), Entity::null());
        EXPECT_FALSE(ctx.get<CanHover>(text)->hovered);
        EXPECT_EQ(ctx.dispatch_pointer_move(center), entity);
        ctx.clear_hover();
        EXPECT_EQ(ctx.hovered(), Entity::null());
        EXPECT_EQ(events, (std::vector<bool>{true, false, true, false}));
        EXPECT_EQ(ctx.dispatch_pointer_move(center), entity);
        int bubbled = 0;
        ctx.attach<CanClick>(panel, CanClick{.on_click = [&](Entity, Point) { ++bubbled; }});
        auto* click = ctx.get<CanClick>(text);
        click->blocks_pointer = false;
        click->on_click = [&](Entity, Point) { EXPECT_TRUE(ctx.remove(text)); };
        EXPECT_TRUE(ctx.dispatch_click(center));
        EXPECT_EQ(bubbled, 1);
        EXPECT_FALSE(ctx.ecs().is_valid(entity));
        ASSERT_TRUE(ctx.update(viewport));
        EXPECT_EQ(ctx.dispatch_pointer_move(center), Entity::null());
    }
} // namespace
