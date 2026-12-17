#include <alib0/ecs.h>
#include <alib0/table.h>
#include <alib0/log.h>
#include <alib0/perf.h>
#include <gtest/gtest.h>

#include <cstdio>
#include <format>
#include <string>
#include <vector>

namespace {

    struct Position {
        float x { 0.0f };
        float y { 0.0f };
    };

    struct Velocity {
        float vx { 1.0f };
        float vy { 2.0f };
    };

    struct Acceleration {
        float ax { 0.5f };
        float ay { -0.5f };
    };

    struct LifecycleComp : alib0::ecs::IBindEntity, alib0::ecs::ISlotComponent {
        int* cleanup_counter { nullptr };
        int value { 0 };

        LifecycleComp() = default;
        LifecycleComp(int* counter, int v) : cleanup_counter(counter), value(v) {}

        void cleanup() {
            if (cleanup_counter != nullptr) {
                ++(*cleanup_counter);
            }
        }

        void update(int delta) {
            value += delta;
        }
    };

    struct PhysicsBody {
        using Dependency = alib0::ecs::ComponentStack<Position, Velocity>;

        Dependency::deptup_t deps {};
        float mass { 1.0f };

        PhysicsBody() = default;
        explicit PhysicsBody(float m) : mass(m) {}

        void bind_dep(Dependency::deptup_t& d) {
            deps = d;
        }

        void step(float dt) {
            auto& pos = alib0::ecs::get<Position>(deps);
            auto& vel = alib0::ecs::get<Velocity>(deps);
            pos.x += vel.vx * dt;
            pos.y += vel.vy * dt;
        }
    };

} // namespace

TEST(Alib0ECS, EntityLifecycleVersioningAndErrorReporting) {
    using namespace alib0::ecs;

    EntityManager em;
    const Entity e1 = em.create_entity();
    const Entity e2 = em.create_entity();
    EXPECT_TRUE(em.is_valid(e1));
    EXPECT_TRUE(em.is_valid(e2));
    EXPECT_EQ(em.entity_count(), 2u);
    EXPECT_EQ(std::format("{}", e1), "Entity(1v0)");

    // 销毁 e1 后槽位回收，新实体复用 id=1 但 version 递增至 1
    ASSERT_TRUE(em.destroy_entity(e1));
    EXPECT_FALSE(em.is_valid(e1));
    EXPECT_EQ(em.entity_count(), 1u);

    const Entity e3 = em.create_entity();
    EXPECT_EQ(e3.id, e1.id);
    EXPECT_EQ(e3.version, e1.version + 1);
    EXPECT_TRUE(em.is_valid(e3));
    EXPECT_FALSE(em.is_valid(e1));

    // 对过期句柄调用 destroy / add_component_reported / remove_component 均通过 Reporter 安全报错
    alib0::Error err;
    EXPECT_FALSE(em.destroy_entity(e1, alib0::Reporter(err)));
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorECS::InvalidEntity));

    err.clear();
    auto bad_ref = em.add_component_reported<Position>(e1, alib0::Reporter(err), 1.0f, 2.0f);
    EXPECT_FALSE(bad_ref.valid());
    ASSERT_EQ(err.size(), 1u);
    EXPECT_EQ(err[0].code, static_cast<std::int64_t>(alib0::ErrorECS::InvalidEntity));

    // EntityWrapper 便捷操作
    auto w = em.create_wrapper();
    auto [p, v] = w.adds<Position, Velocity>();
    p->x = 42.0f;
    v->vx = 3.0f;
    EXPECT_TRUE(w.has<Position>());
    EXPECT_EQ(w.get_raw<Position>()->x, 42.0f);
    EXPECT_TRUE(w.destroy());
    EXPECT_FALSE(w.is_valid());
}

TEST(Alib0ECS, TraitsDependencyInjectionPointerStabilityAndUpdate) {
    using namespace alib0::ecs;

    static_assert(ComponentTraits<LifecycleComp>::cleanup);
    static_assert(ComponentTraits<LifecycleComp>::bind);
    static_assert(ComponentTraits<LifecycleComp>::slot_id);
    static_assert(ComponentTraits<LifecycleComp>::update<int>);
    static_assert(ComponentTraits<PhysicsBody>::dependency);
    static_assert(ComponentTraits<PhysicsBody>::bind_dependency);
    static_assert(!ComponentStack<Position, Velocity>::check_cycle<Position>());
    static_assert(ComponentStack<Position, Velocity, Position>::check_cycle<Position>());

    // 无 RTTI 反射类型名验证
    EXPECT_FALSE(component_type_name<PhysicsBody>().empty());

    EntityManager em;
    int cleanups = 0;

    // 1. 生命周期钩子：bind / slot / update / cleanup
    const Entity e = em.create_entity();
    auto lc = em.add_component<LifecycleComp>(e, &cleanups, 10);
    ASSERT_TRUE(lc.valid());
    EXPECT_EQ(lc->get_bound(), e);
    EXPECT_EQ(lc->get_slot(), static_cast<std::size_t>(e.id - 1));

    em.update<LifecycleComp>(5);
    EXPECT_EQ(lc->value, 15);
    em.update<LifecycleComp>([](Entity ent, LifecycleComp& c) {
        if (ent.id == 1) c.value += 100;
    });
    EXPECT_EQ(lc->value, 115);

    ASSERT_TRUE(em.remove_component<LifecycleComp>(e));
    EXPECT_EQ(cleanups, 1);
    EXPECT_FALSE(em.has_component<LifecycleComp>(e));

    // 2. Dependency 自动挂载 + Hive 100% 稳定指针验证（扩容 5000 个后原依赖指针完全不失效）
    const Entity hero = em.create_entity();
    auto body = em.add_component<PhysicsBody>(hero, 2.5f);
    ASSERT_TRUE(body.valid());
    ASSERT_TRUE(em.has_component<Position>(hero));
    ASSERT_TRUE(em.has_component<Velocity>(hero));

    Position* orig_pos_ptr = em.get_component_raw<Position>(hero);
    Velocity* orig_vel_ptr = em.get_component_raw<Velocity>(hero);
    orig_vel_ptr->vx = 4.0f;
    orig_vel_ptr->vy = -2.0f;

    for (int i = 0; i < 5000; ++i) {
        Entity dummy = em.create_entity();
        em.add_component<Position>(dummy, float(i), float(i));
        em.add_component<Velocity>(dummy, 1.0f, 1.0f);
    }

    // 经历多次 Hive 块扩展后，hero 的 Position/Velocity 指针与依赖引用必须 100% 稳定！
    EXPECT_EQ(em.get_component_raw<Position>(hero), orig_pos_ptr);
    EXPECT_EQ(em.get_component_raw<Velocity>(hero), orig_vel_ptr);
    body->step(2.0f);
    EXPECT_FLOAT_EQ(orig_pos_ptr->x, 8.0f);
    EXPECT_FLOAT_EQ(orig_pos_ptr->y, -4.0f);
}

TEST(Alib0ECS, MultiComponentViewAndArchetypeGroupSync) {
    using namespace alib0::ecs;

    EntityManager em;
    std::vector<Entity> ents;
    for (int i = 0; i < 200; ++i) {
        Entity e = em.create_entity();
        ents.push_back(e);
        em.add_component<Position>(e, float(i), 0.0f);
        if (i % 2 == 0) {
            em.add_component<Velocity>(e, 10.0f, 0.0f);
        }
        if (i % 4 == 0) {
            em.add_component<Acceleration>(e, 1.0f, 0.0f);
        }
    }

    // 1. 即时 View<Position, Velocity, Acceleration>（50 个匹配实体）
    std::size_t view_count = 0;
    for (auto [e, pos, vel, acc] : em.view<Position, Velocity, Acceleration>()) {
        EXPECT_TRUE(em.is_valid(e));
        pos.x += vel.vx + acc.ax;
        ++view_count;
    }
    EXPECT_EQ(view_count, 50u);

    // 2. ArchetypeGroup<Position, Velocity, Acceleration> 回填 + 动态增删同步
    auto& grp = em.group<Position, Velocity, Acceleration>();
    EXPECT_EQ(grp.size(), 50u);

    // 给 ents[2]（原本有 Position + Velocity，无 Acceleration）补上 Acceleration -> 自动入组
    em.add_component<Acceleration>(ents[2], 2.0f, 0.0f);
    EXPECT_EQ(grp.size(), 51u);

    // 移除 ents[0] 的 Velocity -> 自动出组（swap-and-pop）
    ASSERT_TRUE(em.remove_component<Velocity>(ents[0]));
    EXPECT_EQ(grp.size(), 50u);

    // 销毁 ents[4] -> 自动出组
    ASSERT_TRUE(em.destroy_entity(ents[4]));
    EXPECT_EQ(grp.size(), 49u);

    std::size_t grp_iter_count = 0;
    grp.each([&](Entity e, Position& pos, Velocity& vel, Acceleration& acc) {
        EXPECT_TRUE(em.is_valid(e));
        pos.y += vel.vx + acc.ax;
        ++grp_iter_count;
    });
    EXPECT_EQ(grp_iter_count, 49u);

    // 清空管理器 -> ArchetypeGroup 自动同步清空
    em.clear();
    EXPECT_EQ(grp.size(), 0u);
    EXPECT_EQ(em.entity_count(), 0u);
}

TEST(Alib0ECS, SlotIndexDenseAndViewHelpersAndGroupRandomAccess) {
    using namespace alib0::ecs;

    struct SlottedComp : ISlotComponent {
        int v { 0 };
        explicit SlottedComp(int x = 0) : v(x) {}
    };

    EntityManager em;
    // Create 50 entities without SlottedComp first
    for (int i = 0; i < 50; ++i) {
        (void)em.create_entity();
    }
    Entity e50 = em.create_entity();
    Entity e51 = em.create_entity();
    auto r0 = em.add_component<SlottedComp>(e50, 10);
    auto r1 = em.add_component<SlottedComp>(e51, 20);
    // Dense per-pool slot index starts at 0, NOT e.id - 1 (50)
    EXPECT_EQ(r0->get_slot(), 0u);
    EXPECT_EQ(r1->get_slot(), 1u);

    em.remove_component<SlottedComp>(e50);
    Entity e52 = em.create_entity();
    auto r2 = em.add_component<SlottedComp>(e52, 30);
    EXPECT_EQ(r2->get_slot(), 0u); // Reuses freed dense slot 0

    // View::count / empty / for_each + range-for on multi-component view
    em.add_component<Position>(e51, 1.0f, 2.0f);
    em.add_component<Velocity>(e51, 3.0f, 4.0f);
    em.add_component<Position>(e52, 5.0f, 6.0f);
    auto v = em.view<Position, Velocity>();
    EXPECT_EQ(v.count(), 1u);
    EXPECT_FALSE(v.empty());
    std::size_t hits = 0;
    for (auto [ent, p, vel] : v) {
        EXPECT_EQ(ent, e51);
        EXPECT_FLOAT_EQ(p.x, 1.0f);
        EXPECT_FLOAT_EQ(vel.vx, 3.0f);
        ++hits;
    }
    EXPECT_EQ(hits, 1u);

    // ArchetypeGroup::Iterator random access
    auto& grp = em.group<Position>();
    ASSERT_EQ(grp.size(), 2u);
    EXPECT_EQ(std::distance(grp.begin(), grp.end()), 2);
    auto it = grp.begin();
    ++it;
    --it;
    EXPECT_EQ(it, grp.begin());

    // ecs::get<T>(rvalue tuple) returns mutable T&
    Entity e53 = em.create_entity();
    EntityWrapper ew(em, e53);
    alib0::ecs::get<Position>(ew.adds<Position, Velocity>()).x = 99.0f;
    EXPECT_FLOAT_EQ((*em.get_component<Position>(e53))->x, 99.0f);
}

TEST(Alib0ECS, PerfBenchViewVsArchetypeGroup) {
    using namespace alib0::ecs;

    constexpr int kTotal = 50'000;
    EntityManager em(kTotal, 4096);
    for (int i = 0; i < kTotal; ++i) {
        Entity e = em.create_entity();
        em.add_component<Position>(e, float(i), 1.0f);
        if (i % 2 == 0) {
            em.add_component<Velocity>(e, 0.5f, 0.25f);
        }
        if (i % 5 == 0) {
            em.add_component<Acceleration>(e, 0.1f, 0.1f);
        }
    }

    auto& grp = em.group<Position, Velocity, Acceleration>();
    ASSERT_EQ(grp.size(), 5000u);

    auto b_view = alib0::bench("View<P,V,A>.each (50k/5k)", 200, 5, [&]() {
        float acc_sum = 0.0f;
        em.view<Position, Velocity, Acceleration>().each([&](Position& p, Velocity& v, Acceleration& a) {
            v.vx += a.ax;
            p.x += v.vx;
            acc_sum += p.x;
        });
        alib0::do_not_optimize(acc_sum);
    }, 10);

    auto b_group = alib0::bench("ArchetypeGroup<P,V,A>.each", 200, 5, [&]() {
        float acc_sum = 0.0f;
        grp.each([&](Position& p, Velocity& v, Acceleration& a) {
            v.vx += a.ax;
            p.x += v.vx;
            acc_sum += p.x;
        });
        alib0::do_not_optimize(acc_sum);
    }, 10);

    auto cmp = alib0::table::make_table_compare(b_group, b_view);
    std::printf("\n%s\n", cmp.str().c_str());
}

TEST(Alib0ECS, ClearPreservesGenerations) {
    alib0::ecs::EntityManager em;
    auto first = em.create_entity();
    auto second = em.create_entity();
    ASSERT_TRUE(em.destroy_entity(second));
    em.clear();
    auto a = em.create_entity();
    auto b = em.create_entity();
    EXPECT_FALSE(em.destroy_entity(first));
    EXPECT_FALSE(em.destroy_entity(second));
    EXPECT_TRUE(em.is_valid(a));
    EXPECT_TRUE(em.is_valid(b));
    em.clear();
    em.clear();
    EXPECT_NE(em.create_entity(), a);
}
