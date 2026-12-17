#pragma once

#include <age0/components/transform.h>
#include <alib0/ecs/entity.h>

#include <vector>

namespace age0 {

    /// 场景层级父节点组件：
    /// 得益于 alib0::ecs 底层 Hive 稳定地址特性，直接缓存父级 Transform* 与 Parent* 指针，
    /// HierarchySystem 级联更新 world_matrix 时 O(1) 零查表、零递归。
    struct Parent {
        alib0::ecs::Entity entity { alib0::ecs::Entity::null() };
        Transform*         transform { nullptr };
        Parent*            parent_link { nullptr };
        u64                parent_world_version { 0 };
        u64                cache_version { 0 };

        inline void reset() noexcept {
            entity               = alib0::ecs::Entity::null();
            transform            = nullptr;
            parent_link          = nullptr;
            parent_world_version = 0;
            cache_version        = 0;
        }

        [[nodiscard]] inline bool valid() const noexcept {
            return entity.is_valid() && transform != nullptr;
        }
    };

    /// 场景层级子节点列表组件（由 Scene::set_parent / detach_parent 自动维护）
    struct Children {
        std::vector<alib0::ecs::Entity> entities {};

        inline void reset() noexcept {
            entities.clear();
        }
    };

} // namespace age0
