#pragma once

#include <age0/error.h>

namespace age0 {
    class RenderTarget;
    class Scene;
}

namespace age0::internal {

    /// 场景渲染提取协调器：从纯 ECS Scene 提取光源、阴影投射体与可渲染网格并提交至 RenderTarget，
    /// 彻底隔离 Scene 层与 GPU std140/std430 缓冲布局。
    struct SceneRenderer {
        static void submit(Scene& scene, RenderTarget& target, Reporter rep = Reporter::silent());
    };

} // namespace age0::internal
