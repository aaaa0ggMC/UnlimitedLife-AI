#pragma once

#include <age0/error.h>
#include <age0/types.h>

#include <string>
#include <string_view>

namespace age0 {

    /// 实体名称标签组件
    struct Tag {
        std::string name {};

        inline void reset() noexcept { name.clear(); }
    };

    /// 实体可见性与渲染层级组件
    struct Visibility {
        bool visible { true };
        i32  layer { 0 };
        bool cast_shadow { true };
        bool receive_shadow { true };

        inline void reset() noexcept {
            visible = true;
            layer = 0;
            cast_shadow = true;
            receive_shadow = true;
        }
    };

    /// 线速度与角速度组件（用于简单运动积分）
    struct Velocity {
        vec3 linear  { 0.0f, 0.0f, 0.0f };
        vec3 angular { 0.0f, 0.0f, 0.0f };

        inline void reset() noexcept {
            linear  = vec3(0.0f);
            angular = vec3(0.0f);
        }
    };

} // namespace age0
