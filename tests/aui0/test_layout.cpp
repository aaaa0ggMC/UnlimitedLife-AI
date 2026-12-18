#include <aui0/layout.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace {
    using namespace aui0::layout;
    using L = Length;

    TEST(Aui0Layout, GrowShrinkWithClampedSiblings) {
        Engine e;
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
        Engine e;
        int calls = 0;
        const auto group = e.add(e.root(), {.mode = Mode::Column, .height = L::px(100), .padding = 2, .gap = 3});
        const auto label = e.add(group, {.margin = 1}, {&calls, [](void* p, float w) noexcept {
            ++*static_cast<int*>(p);
            return Size{60, w < 60 ? 20.f : 10.f};
        }});
        const auto button = e.add(group, {.height = L::px(15)});
        EXPECT_EQ(e.add(label), NodeId{});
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
        Engine e;
        struct State { Engine& engine; NodeId sibling; int calls; bool committed; } state {e, {}, 0, false};
        const auto box = e.add(e.root(), {.width = L::px(30)}, {&state, nullptr,
            [](void* p, const Change& c) noexcept {
                auto& s = *static_cast<State*>(p);
                ++s.calls;
                s.committed = s.engine.rect(s.sibling).has_value() && s.engine.rect(c.id) == c.after &&
                              !s.engine.remove(s.sibling) && !s.engine.update({1, 1});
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
        Engine e;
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
        Engine e;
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
        // 跨越多个 BitSet word，同时编辑父子、兄弟与不相关分支。
        constexpr unsigned count = 181;
        std::array<Style, count> styles {};
        std::array<NodeId, count> ids {};
        auto build = [&](Engine& tree) {
            ids[0] = tree.root();
            tree.set_style(ids[0], styles[0]);
            for (unsigned i = 1; i < count; ++i) ids[i] = tree.add(ids[(i - 1) / 3], styles[i]);
        };
        Engine e;
        build(e);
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
                switch (pick(10)) {
                case 0: s.mode = static_cast<Mode>(pick(3)); break;
                case 1: s.margin = pick(5); break;
                case 2: s.padding = pick(6); break;
                case 3: s.width = length(); break;
                case 4: s.height = length(); break;
                case 5: s.align = static_cast<Align>(pick(4)); break;
                case 6: s.gap = pick(8); s.justify = static_cast<Justify>(pick(4)); break;
                case 7: s.rotation = pick(360); break;
                case 8: s.grow = pick(3); s.shrink = pick(3); break;
                default: s.min = {float(pick(20)), float(pick(20))}; break;
                }
                ASSERT_TRUE(e.set_style(ids[i], s));
            }
            ASSERT_TRUE(e.update(viewport));
            Engine fresh;
            build(fresh);
            ASSERT_TRUE(fresh.update(viewport));
            for (auto id : ids) {
                ASSERT_EQ(e.rect(id), fresh.rect(id)) << round << ':' << id.index;
                ASSERT_EQ(e.transform(id), fresh.transform(id)) << round << ':' << id.index;
            }
        }
    }

    TEST(Aui0Layout, DynamicChildrenOrderAndInvalidHandles) {
        Engine e;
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
        EXPECT_EQ(fresh.index, left.index);
        EXPECT_NE(fresh, left);
        EXPECT_FALSE(e.remove(left));
        EXPECT_FALSE(e.rect(leaf));
        EXPECT_FALSE(e.invalidate_paint(leaf));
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
        void fill(Rect rect, int color, const PaintItem* item = nullptr) {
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
        void replay(const Engine& e) {
            for (Rect r : e.damage()) fill(r, 0);
            for (const auto& item : e.repaint()) fill(item.clip, 30 + 40 * item.id.index, &item);
        }
    };

    TEST(Aui0Layout, RotationInheritsPivotWithoutChangingSiblingLayout) {
        Engine e;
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
        Engine e;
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
        Engine e;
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
        EXPECT_EQ(e.repaint()[2].id, inside);
        EXPECT_EQ(e.repaint()[2].clip, (Rect{8, 7, 6, 7}));
        verify();
        panel.x = 40;
        ASSERT_TRUE(e.set_style(moving, panel));
        ASSERT_TRUE(e.update(viewport));
        EXPECT_EQ(e.changes().size(), 2u);
        ASSERT_EQ(e.damage().size(), 2u);
        EXPECT_EQ(e.damage()[0], (Rect{0, 1, 16, 22}));
        EXPECT_EQ(e.damage()[1], (Rect{38, 1, 16, 22}));
        EXPECT_EQ(std::ranges::count(e.repaint(), overlay, &PaintItem::id), 2);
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
        Engine e;
        const auto panel = e.add(e.root());
        const auto leaf = e.add(panel);
        ASSERT_TRUE(e.update({100, 100}));
        ASSERT_TRUE(e.set_style(leaf, {.x = 5}));
        ASSERT_TRUE(e.set_style(panel, {.x = 10}));
        ASSERT_TRUE(e.set_style(leaf, {.x = 8}));
        ASSERT_TRUE(e.update({100, 100}));
        ASSERT_EQ(e.changes().size(), 2u);
        EXPECT_EQ(e.changes()[0].id, panel);
        EXPECT_EQ(e.changes()[1].id, leaf);
        EXPECT_EQ(e.changes()[1].before.x, 0);
        EXPECT_EQ(e.changes()[1].after.x, 18);
        ASSERT_TRUE(e.set_style(leaf, {.x = 20}));
        ASSERT_TRUE(e.remove(panel));
        ASSERT_TRUE(e.update({100, 100}));
        EXPECT_TRUE(e.changes().empty());
        EXPECT_EQ(e.repaint().size(), 1u);
    }

    TEST(Aui0Layout, FragmentationFallsBackToOneFullRepaint) {
        Engine e;
        std::array<NodeId, 32> cells;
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
        Engine e;
        auto top = e.add(e.root());
        auto last = top;
        for (int i = 0; i < 20000; ++i) last = e.add(last);
        ASSERT_TRUE(e.update({100, 100}));
        ASSERT_EQ(e.rect(last), (Rect{0, 0, 100, 100}));
        ASSERT_TRUE(e.remove(top));
        ASSERT_TRUE(e.update({100, 100}));
        EXPECT_FALSE(e.rect(last));
        EXPECT_EQ(e.repaint().size(), 1u);
    }
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
