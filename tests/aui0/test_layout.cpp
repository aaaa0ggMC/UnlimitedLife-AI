#include <aui0/layout.h>
#include <aui0/layout/kernel_impl.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory_resource>

namespace {
    using namespace aui0::layout;
    using L = Length;
    struct Empty {};
    TEST(Aui0Layout, EdgesFourSidedPaddingAndMargin) {
        for (auto mode : {Mode::Row, Mode::Column, Mode::Stack}) {
            Engine<Empty> e;
            ASSERT_TRUE(e.set_style(e.root(), {.mode=mode, .padding=Edges::trbl(1,2,3,4)}));
            auto* n = e.add(e.root(), {.width=L::fill(), .height=L::fill(), .margin=Edges::trbl(5,6,7,8)});
            ASSERT_TRUE(e.update({100,80}));
            EXPECT_EQ(e.rect(n), (Rect{12,6,80,64}));
            EXPECT_FALSE(e.set_style(n, {.margin={0,-1,0,0}}));
            EXPECT_EQ(e.add(n, {.padding={0,0,-1,0}}), nullptr);
        }
    }

    TEST(Aui0Layout, OpacityScaleAndClipChildrenNoRelayout) {
        Engine<Empty> e;
        auto* parent = e.add(e.root(), {.width=L::px(40), .height=L::px(40)});
        auto* child = e.add(parent, {.width=L::px(20), .height=L::px(20), .x=45, .opacity=.5f});
        auto update = [&] {
            EXPECT_TRUE(e.update({160,100}));
            EXPECT_EQ(e.stats().measured + e.stats().arranged, 0u);
        };
        ASSERT_TRUE(e.update({160,100}));
        EXPECT_TRUE(child->ink.empty());
        auto s = parent->style;
        s.clip_children = false;
        ASSERT_TRUE(e.set_style(parent,s));
        update();
        EXPECT_EQ(parent->clip, e.root()->clip);
        EXPECT_EQ(e.hit_test({50,10}), child);
        s.opacity = .5f;
        s.scale = {2,1};
        ASSERT_TRUE(e.set_style(parent,s));
        update();
        EXPECT_EQ(child->world_opacity,.25f);
        EXPECT_EQ(child->ink,(Rect{70,0,40,20}));
        EXPECT_EQ(e.hit_test({80,10}),child);
        s.opacity = 0;
        ASSERT_TRUE(e.set_style(parent,s));
        update();
        EXPECT_TRUE(child->ink.empty());
        EXPECT_EQ(e.hit_test({80,10}),e.root());
        s.opacity = 1;
        s.scale.x = 0;
        ASSERT_TRUE(e.set_style(parent,s));
        update();
        EXPECT_TRUE(parent->ink.empty());
        EXPECT_EQ(parent->box.width,40);
        EXPECT_EQ(e.hit_test({20,10}),e.root());
    }
    struct TestPayload {
        void* userdata {};
        Size (*measure_fn)(void*, float) noexcept {};
        void (*layout_fn)(void*, const Change<TestPayload>&) noexcept {};
        bool has_measure() const noexcept { return measure_fn != nullptr; }
        Size measure(float width) const noexcept { return measure_fn(userdata, width); }
        void on_layout(const Change<TestPayload>& c) const noexcept {
            if (layout_fn) layout_fn(userdata, c);
        }
    };

    TEST(Aui0Layout, GrowShrinkWithClampedSiblings) {
        Engine<Empty> e;
        ASSERT_TRUE(e.set_style(e.root(), {.mode = Mode::Row, .padding = 5, .gap = 10}));
        const auto a = e.add(e.root(), {.width = L::percent(25), .height = L::px(30)});
        Style b_style {.width = L::fill(), .max = {40, 100}};
        const auto b = e.add(e.root(), b_style);
        const auto c = e.add(e.root(), {.grow = 2});
        ASSERT_TRUE(e.update({210, 60}));
        EXPECT_EQ(e.rect(a), (Rect{5, 5, 50, 30}));
        EXPECT_EQ(e.rect(b), (Rect{65, 5, 40, 50}));
        EXPECT_EQ(e.rect(c), (Rect{115, 5, 90, 50}));
        ASSERT_TRUE(e.set_style(a, {.width = L::px(100), .min = {90, 0}, .shrink = 1}));
        ASSERT_TRUE(e.set_style(b, {.width = L::px(100), .shrink = 1}));
        ASSERT_TRUE(e.set_style(c, {.width = L::px(20)}));
        ASSERT_TRUE(e.update({210, 60}));
        EXPECT_EQ(e.rect(a), (Rect{5, 5, 90, 50}));
        EXPECT_EQ(e.rect(b), (Rect{105, 5, 70, 50}));
        EXPECT_EQ(e.rect(c), (Rect{185, 5, 20, 50}));
    }

    TEST(Aui0Layout, ContentReflowAndMeasurementCache) {
        Engine<TestPayload> e;
        int calls = 0;
        const auto group = e.add(e.root(), {.mode = Mode::Column, .height = L::px(100), .padding = 2, .gap = 3});
        const auto label = e.add(group, {.margin = 1}, {&calls, [](void* p, float w) noexcept {
            ++*static_cast<int*>(p);
            return Size{60, w < 60 ? 20.f : 10.f};
        }});
        const auto button = e.add(group, {.height = L::px(15)});
        EXPECT_EQ(e.add(label), nullptr);
        ASSERT_TRUE(e.update({100, 110}));
        EXPECT_EQ(e.rect(label), (Rect{3, 3, 94, 10}));
        EXPECT_EQ(e.rect(button), (Rect{2, 17, 96, 15}));
        ASSERT_TRUE(e.update({50, 110}));
        EXPECT_EQ(e.rect(label), (Rect{3, 3, 44, 20}));
        EXPECT_EQ(e.rect(button), (Rect{2, 27, 46, 15}));
        const int old = calls;
        ASSERT_TRUE(e.set_style(button, {.height = L::px(16)}));
        ASSERT_TRUE(e.update({50, 110}));
        ASSERT_TRUE(e.invalidate_paint(label));
        ASSERT_TRUE(e.update({50, 110}));
        EXPECT_TRUE(e.changes().empty());
        ASSERT_EQ(e.damage().size(), 1u);
        EXPECT_EQ(e.damage().front(), *e.rect(label));
        EXPECT_EQ(calls, old);
        ASSERT_TRUE(e.invalidate_measure(label));
        ASSERT_TRUE(e.update({50, 110}));
        EXPECT_GT(calls, old);
        EXPECT_TRUE(e.changes().empty());
        EXPECT_FALSE(e.repaint().empty());
    }

    TEST(Aui0Layout, NotifyAfterCommitAndRejectReentry) {
        Engine<TestPayload> e;
        struct State { Engine<TestPayload>& engine; Node<TestPayload>* sibling; int calls; bool committed; } state {e, {}, 0, false};
        const auto box = e.add(e.root(), {.width = L::px(30)}, {&state, nullptr,
            [](void* p, const Change<TestPayload>& c) noexcept {
                auto& s = *static_cast<State*>(p);
                ++s.calls;
                s.committed = s.engine.rect(s.sibling).has_value() && s.engine.rect(c.node) == c.after &&
                              s.engine.hit_test({1, 1}) == s.sibling && !s.engine.remove(s.sibling) && !s.engine.update({1, 1});
            }});
        state.sibling = e.add(e.root());
        ASSERT_TRUE(e.update({90, 80}));
        EXPECT_TRUE(state.committed);
        EXPECT_EQ(state.calls, 1);
        ASSERT_TRUE(e.update({90, 80}));
        EXPECT_TRUE(e.repaint().empty());
        EXPECT_TRUE(e.damage().empty());
        ASSERT_TRUE(e.update({90, 80}, true));
        EXPECT_EQ(e.repaint().size(), 3u);
        EXPECT_EQ(state.calls, 1);
        ASSERT_TRUE(e.set_style(box, {.width = L::px(30), .x = 5}));
        ASSERT_TRUE(e.set_style(box, {.width = L::px(30), .x = 10}));
        ASSERT_TRUE(e.update({90, 80}));
        ASSERT_EQ(e.changes().size(), 1u);
        const auto c = e.changes().front();
        EXPECT_TRUE(c.moved());
        EXPECT_FALSE(c.initial || c.resized());
        EXPECT_EQ(c.before.x, 0);
        EXPECT_EQ(c.after.x, 10);
        EXPECT_EQ(state.calls, 2);
    }

    TEST(Aui0Layout, PropagationStopsAtUnchangedSizeAndFixedAncestor) {
        Engine<TestPayload> e;
        const auto fixed = e.add(e.root(), {.mode = Mode::Column, .width = L::px(100), .height = L::px(80)});
        const auto group = e.add(fixed, {.mode = Mode::Column});
        float height = 10;
        const auto label = e.add(group, {}, {&height, [](void* data, float) noexcept {
            return Size{20, *static_cast<float*>(data)};
        }});
        const auto slider = e.add(group, {.height = L::px(8)});
        const auto button = e.add(fixed, {.height = L::px(15)});
        for (int i = 0; i < 128; ++i) (void)e.add(e.root());
        ASSERT_TRUE(e.update({300, 200}));
        ASSERT_TRUE(e.invalidate_measure(label));
        ASSERT_TRUE(e.update({300, 200}));
        EXPECT_EQ(e.stats().measured, 2u);
        EXPECT_EQ(e.stats().arranged, 0u);
        EXPECT_EQ(e.stats().committed, 0u);
        EXPECT_FALSE(e.damage().empty());
        height = 25;
        ASSERT_TRUE(e.invalidate_measure(label));
        ASSERT_TRUE(e.update({300, 200}));
        EXPECT_EQ(e.rect(slider)->y, 25);
        EXPECT_EQ(e.rect(button)->y, 33);
        EXPECT_EQ(e.stats().measured, 3u);
        EXPECT_EQ(e.stats().arranged, 2u);
        EXPECT_EQ(e.stats().committed, 4u);
        EXPECT_EQ(e.changes().size(), 4u);
    }

    TEST(Aui0Layout, WidthReflowsHeightAcrossAxes) {
        Engine<TestPayload> e;
        const auto row = e.add(e.root(), {.mode = Mode::Row});
        const auto panel = e.add(row, {.width = L::px(40)});
        const auto group = e.add(row, {.mode = Mode::Column, .width = L::fill()});
        const auto label = e.add(group, {}, {nullptr, [](void*, float width) noexcept {
            return Size{50, width < 50 ? 24.f : 12.f};
        }});
        const auto next = e.add(group, {.height = L::px(10)});
        ASSERT_TRUE(e.update({100, 100}));
        EXPECT_EQ(e.rect(next)->y, 12);
        ASSERT_TRUE(e.set_style(panel, {.width = L::px(60)}));
        ASSERT_TRUE(e.update({100, 100}));
        EXPECT_EQ(e.rect(label), (Rect{60, 0, 40, 24}));
        EXPECT_EQ(e.rect(next)->y, 24);
    }

    TEST(Aui0Layout, BatchedIncrementalMatchesFreshLayout) {
        // 跨越多个 Hive block，同时编辑父子、兄弟与不相关分支，并包含叶节点测量回调。
        constexpr unsigned count = 181;
        std::array<Style, count> styles {};
        std::array<float, count> content_widths {};
        std::array<Node<TestPayload>*, count> ids {};
        auto is_measured = [](unsigned i) { return 3 * i + 1 >= count && (i & 1u) == 0; };
        auto measure_leaf = [](void* data, float width) noexcept {
            const float nat = *static_cast<const float*>(data);
            return Size{nat, width < nat ? 22.f : 11.f};
        };
        auto build = [&](Engine<TestPayload>& tree, auto& ids) {
            ids[0] = tree.root();
            tree.set_style(ids[0], styles[0]);
            for (unsigned i = 1; i < count; ++i) {
                TestPayload b = is_measured(i) ? TestPayload{&content_widths[i], measure_leaf} : TestPayload{};
                ids[i] = tree.add(ids[(i - 1) / 3], styles[i], b);
            }
        };
        for (unsigned i = 0; i < count; ++i) content_widths[i] = 20.f + float(i % 7) * 8.f;
        Engine<TestPayload> e;
        build(e, ids);
        const Size viewport {480, 320};
        ASSERT_TRUE(e.update(viewport));
        unsigned seed = 12345;
        auto pick = [&](unsigned n) {
            seed = seed * 1664525u + 1013904223u;
            return (seed >> 8) % n;
        };
        auto length = [&] {
            const auto kind = pick(4);
            if (kind == 0) return L::fill();
            if (kind == 1) return L::px(pick(90));
            if (kind == 2) return L::percent(pick(100));
            return L{};
        };
        for (int round = 0; round < 250; ++round) {
            for (int k = 0; k < 6; ++k) {
                const auto i = pick(count);
                auto& s = styles[i];
                switch (pick(14)) {
                case 0: s.mode = static_cast<Mode>(pick(3)); break;
                case 1: s.margin = pick(5); break;
                case 2: s.padding = pick(6); break;
                case 3: s.width = length(); break;
                case 4: s.height = length(); break;
                case 5: s.align = static_cast<Align>(pick(4)); break;
                case 6: s.gap = pick(8); s.justify = static_cast<Justify>(pick(4)); break;
                case 7: s.rotation = pick(360); break;
                case 8: s.grow = pick(3); s.shrink = pick(3); break;
                case 9:
                    s.min = {float(pick(20)), float(pick(20))};
                    s.max = {std::max(s.min.width, float(pick(160))), std::max(s.min.height, float(pick(160)))};
                    break;
                case 10: s.x = float(int(pick(21)) - 10); s.y = float(int(pick(21)) - 10); break;
                case 11: s.pivot = {float(pick(5)) * 0.25f, float(pick(5)) * 0.25f}; break;
                case 12: s.outset = float(pick(6)); break;
                default:
                    if (is_measured(i)) {
                        content_widths[i] = 10.f + float(pick(80));
                        ASSERT_TRUE(e.invalidate_measure(ids[i]));
                    }
                    break;
                }
                ASSERT_TRUE(e.set_style(ids[i], s));
            }
            ASSERT_TRUE(e.update(viewport));
            Engine<TestPayload> fresh;
            decltype(ids) fresh_ids {};
            build(fresh, fresh_ids);
            ASSERT_TRUE(fresh.update(viewport));
            for (unsigned i = 0; i < count; ++i) {
                ASSERT_EQ(e.rect(ids[i]), fresh.rect(fresh_ids[i])) << round << ':' << i;
                ASSERT_EQ(e.transform(ids[i]), fresh.transform(fresh_ids[i])) << round << ':' << i;
                ASSERT_EQ(e.bounds(ids[i]), fresh.bounds(fresh_ids[i])) << round << ':' << i;
            }
        }
    }

    TEST(Aui0Layout, DynamicChildrenOrderAndInvalidHandles) {
        Engine<Empty> e;
        ASSERT_TRUE(e.set_style(e.root(), {.mode = Mode::Row, .align = Align::Center,
                                           .justify = Justify::SpaceBetween}));
        const auto left = e.add(e.root(), {.mode = Mode::Column});
        const auto middle = e.add(e.root(), {.width = L::px(20)});
        const auto right = e.add(e.root(), {.width = L::px(10)});
        const auto leaf = e.add(left, {.width = L::px(16), .height = L::px(8)});
        ASSERT_TRUE(e.update({100, 20}));
        EXPECT_EQ(e.rect(leaf), (Rect{0, 6, 16, 8}));
        EXPECT_EQ(e.rect(middle)->x, 43);
        EXPECT_EQ(e.rect(right)->x, 90);
        ASSERT_TRUE(e.remove(left));
        const auto fresh = e.add(e.root(), {.width = L::px(30)});
        ASSERT_NE(fresh, nullptr);
        EXPECT_EQ(e.node_count(), 4u);
        EXPECT_FALSE(e.remove(nullptr));
        EXPECT_FALSE(e.rect(nullptr));
        EXPECT_FALSE(e.invalidate_paint(nullptr));
        EXPECT_FALSE(e.remove(e.root()));
        EXPECT_FALSE(e.set_style(fresh, {.margin = -1}));
        EXPECT_FALSE(e.update({-1, 20}));
        ASSERT_TRUE(e.update({100, 20}));
        EXPECT_EQ(e.rect(fresh)->x, 70);
        EXPECT_EQ(e.rect(middle)->x, 0);
        EXPECT_EQ(e.rect(right)->x, 40);
    }

    // 用半透明灰度绘制；漏掉不动的兄弟、错序或同一像素重复混合都会改变结果。
    struct Canvas {
        std::array<int, 64 * 32> pixels {};
        void fill(Rect rect, int color, const PaintItem<Empty>* item = nullptr) {
            for (int y = 0; y < 32; ++y) {
                for (int x = 0; x < 64; ++x) {
                    if (x + .5f < rect.x || x + .5f >= rect.x + rect.width ||
                        y + .5f < rect.y || y + .5f >= rect.y + rect.height) continue;
                    if (item && !item->covers({x + .5f, y + .5f})) continue;
                    int& pixel = pixels[y * 64 + x];
                    pixel = color ? (pixel + color) / 2 : 0;
                }
            }
        }
        void replay(const Engine<Empty>& e) {
            for (Rect r : e.damage()) fill(r, 0);
            for (const auto& item : e.repaint()) fill(item.clip, 30 + 40 * item.node->slot_index, &item);
        }
    };

    TEST(Aui0Layout, RotationInheritsPivotWithoutChangingSiblingLayout) {
        Engine<Empty> e;
        ASSERT_TRUE(e.set_style(e.root(), {.mode = Mode::Row}));
        Style s {.width = L::px(30), .height = L::px(10), .x = 10, .y = 10};
        auto panel = e.add(e.root(), s);
        auto child = e.add(panel, {.width = L::px(4), .height = L::px(3), .x = 2, .y = 1});
        auto sibling = e.add(e.root());
        ASSERT_TRUE(e.update({80, 60}));
        const auto original = e.rect(sibling);
        s.rotation = 90;
        ASSERT_TRUE(e.set_style(panel, s));
        ASSERT_TRUE(e.update({80, 60}));
        EXPECT_EQ(e.stats().measured + e.stats().arranged, 0u);
        EXPECT_EQ(e.stats().committed, 2u);
        ASSERT_EQ(e.changes().size(), 2u);
        EXPECT_TRUE(e.changes()[0].rotated());
        EXPECT_TRUE(e.changes()[1].rotated());
        EXPECT_FALSE(e.changes()[0].resized());
        EXPECT_EQ(e.rect(panel), (Rect{10, 10, 30, 10}));
        EXPECT_EQ(e.bounds(panel), (Rect{20, 0, 10, 30}));
        EXPECT_EQ(e.transform(child)->map({0, 0}), (Point{29, 2}));
        EXPECT_EQ(e.rect(sibling), original);
        s.pivot = {0, 0};
        ASSERT_TRUE(e.set_style(panel, s));
        ASSERT_TRUE(e.update({80, 60}));
        EXPECT_EQ(e.bounds(panel), (Rect{0, 10, 10, 30}));
        EXPECT_EQ(e.transform(child)->unmap({9, 12}), (Point{0, 0}));
        s.rotation = std::numeric_limits<float>::infinity();
        EXPECT_FALSE(e.set_style(panel, s));
    }

    TEST(Aui0Layout, RotatedClipAndDamageMatchFullPixels) {
        Engine<Empty> e;
        Canvas retained;
        Style panel {.width = L::px(16), .height = L::px(16), .x = 24, .y = 8, .rotation = 45};
        const auto p = e.add(e.root(), panel);
        Style inner {.width = L::px(40), .height = L::px(40), .x = -12, .y = -12, .rotation = -45};
        const auto child = e.add(p, inner);
        const Size viewport {64, 32};
        ASSERT_TRUE(e.update(viewport));
        ASSERT_EQ(e.repaint().size(), 3u);
        const auto item = e.repaint().back();
        ASSERT_NE(item.mask, nullptr);
        EXPECT_TRUE(item.covers({32, 16}));
        EXPECT_FALSE(item.covers({22, 6})); // 子节点和外接框内，但在旋转父节点之外
        retained.replay(e);
        for (int i = 0; i < 40; ++i) {
            panel.rotation = i * 13.f;
            panel.x = i % 36;
            inner.rotation = i * -7.f;
            ASSERT_TRUE(e.set_style(p, panel));
            ASSERT_TRUE(e.set_style(child, inner));
            ASSERT_TRUE(e.update(viewport));
            retained.replay(e);
            ASSERT_TRUE(e.update(viewport, true));
            Canvas full;
            full.replay(e);
            ASSERT_EQ(retained.pixels, full.pixels) << i;
        }
    }

    TEST(Aui0Layout, DamageRestoresExposedPixelsAndTranslucentOverlays) {
        Engine<Empty> e;
        Canvas retained;
        const Size viewport {64, 32};
        auto verify = [&] {
            retained.replay(e);
            ASSERT_TRUE(e.update(viewport, true));
            Canvas full;
            full.replay(e);
            EXPECT_EQ(retained.pixels, full.pixels);
        };
        Style panel {.width = L::px(12), .height = L::px(18), .x = 2, .y = 3, .outset = 2};
        const auto moving = e.add(e.root(), panel);
        const auto overlay = e.add(e.root(), {.width = L::px(51), .height = L::px(10), .x = 4, .y = 5});
        const auto inside = e.add(moving, {.width = L::px(30), .height = L::px(7), .x = 6, .y = 4});
        ASSERT_TRUE(e.update(viewport));
        ASSERT_EQ(e.repaint().size(), 4u);
        EXPECT_EQ(e.repaint()[2].node, inside);
        EXPECT_EQ(e.repaint()[2].clip, (Rect{8, 7, 6, 7}));
        verify();
        panel.x = 40;
        ASSERT_TRUE(e.set_style(moving, panel));
        ASSERT_TRUE(e.update(viewport));
        EXPECT_EQ(e.changes().size(), 2u);
        ASSERT_EQ(e.damage().size(), 2u);
        EXPECT_EQ(e.damage()[0], (Rect{0, 1, 16, 22}));
        EXPECT_EQ(e.damage()[1], (Rect{38, 1, 16, 22}));
        EXPECT_EQ(std::ranges::count(e.repaint(), overlay, &PaintItem<Empty>::node), 2);
        verify();
        for (int i = 0; i < 80; ++i) {
            panel.x = (i * 7 % 84) - 12.25f;
            panel.width = L::px(5 + (i % 18));
            ASSERT_TRUE(e.set_style(moving, panel));
            if (i % 5 == 0) {
                ASSERT_TRUE(e.invalidate_paint(overlay));
            }
            ASSERT_TRUE(e.update(viewport));
            verify();
        }
        ASSERT_TRUE(e.remove(moving));
        ASSERT_TRUE(e.update(viewport));
        EXPECT_TRUE(e.changes().empty());
        EXPECT_FALSE(e.damage().empty());
        verify();
    }

    TEST(Aui0Layout, NestedOffsetsCommitOnceInPaintOrder) {
        Engine<Empty> e;
        const auto panel = e.add(e.root());
        const auto leaf = e.add(panel);
        ASSERT_TRUE(e.update({100, 100}));
        ASSERT_TRUE(e.set_style(leaf, {.x = 5}));
        ASSERT_TRUE(e.set_style(panel, {.x = 10}));
        ASSERT_TRUE(e.set_style(leaf, {.x = 8}));
        ASSERT_TRUE(e.update({100, 100}));
        ASSERT_EQ(e.changes().size(), 2u);
        EXPECT_EQ(e.changes()[0].node, panel);
        EXPECT_EQ(e.changes()[1].node, leaf);
        EXPECT_EQ(e.changes()[1].before.x, 0);
        EXPECT_EQ(e.changes()[1].after.x, 18);
        ASSERT_TRUE(e.set_style(leaf, {.x = 20}));
        ASSERT_TRUE(e.remove(panel));
        ASSERT_TRUE(e.update({100, 100}));
        EXPECT_TRUE(e.changes().empty());
        EXPECT_EQ(e.repaint().size(), 1u);
    }

    TEST(Aui0Layout, FragmentationFallsBackToOneFullRepaint) {
        Engine<Empty> e;
        std::array<Node<Empty>*, 32> cells;
        for (unsigned i = 0; i < cells.size(); ++i) {
            cells[i] = e.add(e.root(), {.width = L::px(1), .x = 2.f * i});
        }
        ASSERT_TRUE(e.update({64, 10}));
        for (auto id : cells) ASSERT_TRUE(e.invalidate_paint(id));
        ASSERT_TRUE(e.update({64, 10}));
        ASSERT_EQ(e.damage().size(), 1u);
        EXPECT_EQ(e.damage()[0], (Rect{0, 0, 64, 10}));
        EXPECT_EQ(e.repaint().size(), cells.size() + 1);
    }

    TEST(Aui0Layout, VeryDeepTreeAndSubtreeRemoval) {
        Engine<Empty> e;
        auto top = e.add(e.root());
        auto last = top;
        for (int i = 0; i < 20000; ++i) last = e.add(last);
        ASSERT_TRUE(e.update({100, 100}));
        ASSERT_EQ(e.rect(last), (Rect{0, 0, 100, 100}));
        EXPECT_EQ(e.hit_test({50, 50}), last);
        ASSERT_TRUE(e.remove(top));
        ASSERT_TRUE(e.update({100, 100}));
        EXPECT_EQ(e.node_count(), 1u);
        EXPECT_EQ(e.repaint().size(), 1u);
    }

    TEST(Aui0Layout, TransformedDetectsPivotAndRotatedParentResize) {
        Engine<Empty> e;
        Style panel_style {.width = L::px(30), .height = L::px(10), .x = 10, .y = 10, .rotation = 90};
        const auto panel = e.add(e.root(), panel_style);
        const auto child = e.add(panel, {.width = L::px(4), .height = L::px(4)});
        ASSERT_TRUE(e.update({100, 100}));
        panel_style.pivot = {0, 0};
        ASSERT_TRUE(e.set_style(panel, panel_style));
        ASSERT_TRUE(e.update({100, 100}));
        ASSERT_EQ(e.changes().size(), 2u);
        for (const auto& c : e.changes()) {
            EXPECT_FALSE(c.moved());
            EXPECT_FALSE(c.resized());
            EXPECT_FALSE(c.rotated());
            EXPECT_TRUE(c.transformed());
        }
        panel_style.pivot = {0.5f, 0.5f};
        ASSERT_TRUE(e.set_style(panel, panel_style));
        ASSERT_TRUE(e.update({100, 100}));
        panel_style.width = L::px(50);
        ASSERT_TRUE(e.set_style(panel, panel_style));
        ASSERT_TRUE(e.update({100, 100}));
        ASSERT_EQ(e.changes().size(), 2u);
        EXPECT_EQ(e.changes()[1].node, child);
        EXPECT_FALSE(e.changes()[1].moved());
        EXPECT_FALSE(e.changes()[1].rotated());
        EXPECT_TRUE(e.changes()[1].transformed());
    }

    TEST(Aui0Layout, OutsetSkipsCleanSubtreeAndKeepsPreorder) {
        Engine<Empty> e;
        Style panel_style {.width = L::px(40), .height = L::px(40), .x = 10, .y = 10};
        const auto panel = e.add(e.root(), panel_style);
        for (int i = 0; i < 64; ++i) (void)e.add(panel, {.width = L::px(2), .height = L::px(2)});
        const auto target = e.add(panel, {.width = L::px(5), .height = L::px(5)});
        const auto sibling = e.add(e.root(), {.width = L::px(5), .height = L::px(5)});
        ASSERT_TRUE(e.update({100, 100}));
        panel_style.outset = 6;
        ASSERT_TRUE(e.set_style(panel, panel_style));
        ASSERT_TRUE(e.update({100, 100}));
        EXPECT_EQ(e.stats().committed, 1u);
        EXPECT_TRUE(e.changes().empty());
        ASSERT_EQ(e.damage().size(), 1u);
        EXPECT_EQ(e.damage().front(), (Rect{4, 4, 52, 52}));
        // 同时修改 panel 的 outset 与其内部 target、外部 sibling 的位移，须保持先序。
        panel_style.outset = 2;
        ASSERT_TRUE(e.set_style(panel, panel_style));
        ASSERT_TRUE(e.set_style(target, {.width = L::px(5), .height = L::px(5), .x = 3}));
        ASSERT_TRUE(e.set_style(sibling, {.width = L::px(5), .height = L::px(5), .x = 7}));
        ASSERT_TRUE(e.update({100, 100}));
        EXPECT_EQ(e.stats().committed, 3u);
        ASSERT_EQ(e.changes().size(), 2u);
        EXPECT_EQ(e.changes()[0].node, target);
        EXPECT_EQ(e.changes()[1].node, sibling);
    }

    TEST(Aui0Layout, HugeFiniteSizesAvoidNaN) {
        Engine<Empty> e;
        ASSERT_TRUE(e.set_style(e.root(), {.mode = Mode::Row}));
        const float huge = 3e38f;
        const auto a = e.add(e.root(), {.width = L::px(huge), .shrink = 2});
        const auto b = e.add(e.root(), {.width = L::px(huge), .shrink = 2});
        ASSERT_TRUE(e.update({100, 100}));
        const auto ra = e.rect(a), rb = e.rect(b);
        ASSERT_TRUE(ra && rb);
        EXPECT_TRUE(std::isfinite(ra->width) && std::isfinite(ra->x));
        EXPECT_TRUE(std::isfinite(rb->width) && std::isfinite(rb->x));
    }

    TEST(Aui0Layout, ReparentAndReorderIncremental) {
        Engine<Empty> e;
        const Size viewport {64, 32};
        Canvas retained;
        auto* a = e.add(e.root(), {.width = L::px(20), .x = 4, .rotation = 30});
        auto* b = e.add(a, {.width = L::px(15), .rotation = -30});
        auto* leaf = e.add(b);
        auto* c = e.add(e.root(), {.width = L::px(20), .x = 40});
        auto* overlay = e.add(c);
        ASSERT_TRUE(e.update(viewport));
        ASSERT_NE(b->child_mask, nullptr);
        retained.replay(e);
        EXPECT_FALSE(e.reparent(e.root(), c));
        EXPECT_FALSE(e.reparent(a, leaf));
        EXPECT_FALSE(e.reparent(b, b));
        ASSERT_TRUE(e.reparent(b, c));
        EXPECT_EQ(c->next_layer.back(), b);
        EXPECT_EQ(b->parent, c);
        ASSERT_TRUE(e.remove(a));
        ASSERT_TRUE(e.update(viewport));
        EXPECT_EQ(e.stats().committed, 2u);
        EXPECT_LT(e.stats().measured, 2 * e.node_count());
        EXPECT_EQ(e.rect(leaf)->x, 40);
        EXPECT_EQ(b->own_mask.parent, nullptr);
        auto verify = [&] {
            retained.replay(e);
            ASSERT_TRUE(e.update(viewport, true));
            Canvas full;
            full.replay(e);
            EXPECT_EQ(retained.pixels, full.pixels);
        };
        verify();
        ASSERT_TRUE(e.reparent(b, c, 0));
        EXPECT_EQ(c->next_layer.back(), overlay);
        ASSERT_TRUE(e.update(viewport));
        EXPECT_TRUE(e.changes().empty());
        EXPECT_FALSE(e.damage().empty());
        verify();
        ASSERT_TRUE(e.reparent(b, c));
        EXPECT_EQ(c->next_layer.back(), b);
        ASSERT_TRUE(e.update(viewport));
        EXPECT_FALSE(e.damage().empty());
        verify();
    }

    TEST(Aui0Layout, HitTestRotatedClippedAndAcceptFilter) {
        Engine<Empty> e;
        auto* bottom = e.add(e.root());
        auto* panel = e.add(e.root(), {.width = L::px(16), .height = L::px(16), .x = 24, .y = 8, .rotation = 45});
        auto* top = e.add(panel, {.width = L::px(40), .height = L::px(40), .x = -12, .y = -12, .rotation = -45});
        const Point center {32, 16};
        EXPECT_EQ(e.hit_test(center), nullptr);
        ASSERT_TRUE(e.update({64, 32}));
        EXPECT_EQ(e.hit_test(center), top);
        EXPECT_EQ(e.hit_test({22, 6}), bottom);
        EXPECT_EQ(e.hit_test({64, 16}), nullptr);
        static Engine<Empty>* active;
        active = &e;
        EXPECT_EQ(e.hit_test(center, [](const Node<Empty>& n) noexcept {
            EXPECT_EQ(active->hit_test({32, 16}), nullptr);
            EXPECT_FALSE(active->invalidate_paint(active->root()));
            return n.style.rotation == 0;
        }), bottom);
        active = nullptr;
        ASSERT_TRUE(e.reparent(bottom, e.root()));
        EXPECT_EQ(e.hit_test(center), nullptr);
        ASSERT_TRUE(e.update({64, 32}));
        EXPECT_EQ(e.hit_test(center), bottom);
    }

    TEST(Aui0Layout, UIWrapperAndECSIntegration) {
        using aui0::ui::UIWrapper;
        using aui0::ui::BaseComponent;
        using alib0::ecs::EntityWrapper;
        alib0::ecs::EntityManager em;
        UIWrapper label(em), invalid(em);
        ASSERT_TRUE(invalid.destroy());
        UIEngine rejected(invalid);
        EXPECT_EQ(rejected.root(), nullptr);
        EXPECT_FALSE(rejected.update({10, 10}));
        static int measures, layouts, destroys;
        measures = layouts = destroys = 0;
        std::optional<UIWrapper> root;
        {
            UIEngine e{UIWrapper(em)};
            ASSERT_NE(e.root(), nullptr);
            root.emplace(e.root()->data);
            EXPECT_EQ(root->node(), e.root());
            auto* n = e.add(e.root(), {}, label);
            ASSERT_NE(n, nullptr);
            ASSERT_NE(label.base(), nullptr);
            EXPECT_EQ(label.node(), n);
            EXPECT_EQ(e.add(e.root(), {}, invalid), nullptr);
            EXPECT_EQ(e.add(e.root(), {}, label), nullptr);
            EXPECT_EQ(e.node_count(), 2u);
            label.base()->measure_fn = [](EntityWrapper, float) noexcept {
                ++measures;
                return Size{18, 12};
            };
            label.base()->on_layout_fn = [](EntityWrapper w, const UIChange& c) noexcept {
                EXPECT_EQ(w.get_raw<BaseComponent>()->node, c.node);
                ++layouts;
            };
            root->base()->on_destroy_fn = label.base()->on_destroy_fn = [](EntityWrapper w) noexcept {
                EXPECT_EQ(w.get_raw<BaseComponent>()->node, nullptr);
                ++destroys;
            };
            ASSERT_TRUE(e.set_style(e.root(), {.align = Align::Start}));
            ASSERT_TRUE(e.update({80, 40}));
            EXPECT_EQ(e.rect(n), (Rect{0, 0, 18, 12}));
            EXPECT_EQ(measures, 2);
            EXPECT_EQ(layouts, 1);
        }
        EXPECT_EQ(destroys, 2);
        EXPECT_EQ(root->node(), nullptr);
        EXPECT_EQ(label.node(), nullptr);
    }

    TEST(Aui0Layout, DiscardPixelsDoesNotRelayout) {
        Engine<Empty> e;
        ASSERT_NE(e.add(e.root()), nullptr);
        ASSERT_TRUE(e.update({64, 32}));
        ASSERT_TRUE(e.update({64, 32}, true));
        EXPECT_EQ(e.stats().measured, 0u);
        EXPECT_EQ(e.stats().arranged, 0u);
        EXPECT_EQ(e.stats().committed, 0u);
        ASSERT_EQ(e.damage().size(), 1u);
        EXPECT_EQ(e.damage().front(), (Rect{0, 0, 64, 32}));
        EXPECT_EQ(e.repaint().size(), 2u);
    }

    TEST(Aui0Layout, UpdateRecoversAfterAllocationFailure) {
        struct ToggleResource : std::pmr::memory_resource {
            int fail_after = -1;
            void* do_allocate(std::size_t bytes, std::size_t alignment) override {
                if (fail_after == 0) throw std::bad_alloc();
                if (fail_after > 0) --fail_after;
                return std::pmr::get_default_resource()->allocate(bytes, alignment);
            }
            void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override {
                std::pmr::get_default_resource()->deallocate(p, bytes, alignment);
            }
            bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
                return this == &other;
            }
        } mr;
        Engine<Empty> e(&mr);
        const auto a = e.add(e.root(), {.width = L::px(20), .height = L::px(20)});
        const auto b = e.add(e.root(), {.width = L::px(20), .height = L::px(20), .x = 40});
        ASSERT_TRUE(e.update({100, 100}));
        for (int i = 0; i < 8; ++i) (void)e.add(e.root(), {.width = L::px(5), .height = L::px(5)});
        ASSERT_TRUE(e.set_style(a, {.width = L::px(20), .height = L::px(20), .x = 10}));
        mr.fail_after = 2; // 放行前两次分配，在 update 中途失败
        EXPECT_THROW((void)e.update({200, 100}), std::bad_alloc);
        mr.fail_after = -1;
        ASSERT_TRUE(e.update({200, 100}));
        EXPECT_EQ(e.rect(a), (Rect{10, 0, 20, 20}));
        EXPECT_EQ(e.rect(b), (Rect{40, 0, 20, 20}));
        ASSERT_EQ(e.damage().size(), 1u);
        EXPECT_EQ(e.damage().front(), (Rect{0, 0, 200, 100}));
        // 视口不变、结构稳定时的增量 update 中途失败（m_damage/m_repaint 扩容）也须完整恢复。
        ASSERT_TRUE(e.set_style(a, {.width = L::px(20), .height = L::px(20), .x = 0}));
        ASSERT_TRUE(e.set_style(b, {.width = L::px(20), .height = L::px(20), .x = 60}));
        mr.fail_after = 0;
        EXPECT_THROW((void)e.update({200, 100}), std::bad_alloc);
        mr.fail_after = -1;
        ASSERT_TRUE(e.update({200, 100}));
        EXPECT_EQ(e.rect(a), (Rect{0, 0, 20, 20}));
        EXPECT_EQ(e.rect(b), (Rect{60, 0, 20, 20}));
        ASSERT_EQ(e.damage().size(), 1u);
        EXPECT_EQ(e.damage().front(), (Rect{0, 0, 200, 100}));
    }

    TEST(Aui0Layout, LocalZOrderZeroRelayoutAndHitTestIf) {
        Engine<Empty> e;
        auto* a = e.add(e.root(), {.width = L::px(60), .height = L::px(60)});
        auto* b = e.add(e.root(), {.width = L::px(60), .height = L::px(60)});
        auto* b_child = e.add(b, {.width = L::px(40), .height = L::px(40)});
        ASSERT_TRUE(e.update({100, 100}));
        EXPECT_FALSE(e.root()->has_z_children);
        EXPECT_EQ(e.hit_test({20, 20}), b_child);

        // Elevate `a` above `b` via local Style::z_order -> zero relayout, reordered paint & hit-test.
        auto st_a = a->style;
        st_a.z_order = 10;
        ASSERT_TRUE(e.set_style(a, st_a));
        ASSERT_TRUE(e.update({100, 100}));
        EXPECT_TRUE(e.root()->has_z_children);
        EXPECT_EQ(e.stats().measured, 0u);
        EXPECT_EQ(e.stats().arranged, 0u);
        EXPECT_FALSE(e.damage().empty());
        EXPECT_EQ(e.hit_test({20, 20}), a);

        // Verify paint order: `b` comes before `a` in repaint().
        std::size_t pos_a = SIZE_MAX, pos_b = SIZE_MAX;
        for (std::size_t i = 0; i < e.repaint().size(); ++i) {
            if (e.repaint()[i].node == a) pos_a = i;
            if (e.repaint()[i].node == b) pos_b = i;
        }
        ASSERT_NE(pos_a, SIZE_MAX);
        ASSERT_NE(pos_b, SIZE_MAX);
        EXPECT_LT(pos_b, pos_a);

        // hit_test_if pruning: skipping `a` AND skipping `b` entire subtree falls through to root.
        auto* hit_skip_a = e.hit_test_if({20, 20},
            [a](const Node<Empty>& n) noexcept { return &n != a; },
            [](const Node<Empty>&) noexcept { return true; });
        EXPECT_EQ(hit_skip_a, b_child);
        auto* hit_skip_ab = e.hit_test_if({20, 20},
            [a, b](const Node<Empty>& n) noexcept { return &n != a && &n != b; },
            [](const Node<Empty>&) noexcept { return true; });
        EXPECT_EQ(hit_skip_ab, e.root());

        // Reset z_order back to 0 clears fast-path flag.
        st_a.z_order = 0;
        ASSERT_TRUE(e.set_style(a, st_a));
        EXPECT_FALSE(e.root()->has_z_children);
        EXPECT_TRUE(e.reserve_pending(8));
    }
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
