#pragma once

#include <age0/context.h>
#include <age0/model/types.h>
#include <age0/scene.h>
#include <alib0/io.h>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace age0 {

    namespace internal {
        struct ModelState;
    }

    /// 引擎级 3D 模型资产：封装已上传的 MeshId / MaterialId 列表及节点层级模板，支持多次实例化至任意 Scene
    class Model {
    public:
        Model() noexcept = default;
        ~Model();

        Model(const Model&) = delete;
        Model& operator=(const Model&) = delete;

        Model(Model&& other) noexcept;
        Model& operator=(Model&& other) noexcept;

        /// 由单个过程式/自定义 MeshData 与可选 MaterialData 构建模型（默认冲突时通过 rep 报错）
        bool create_from_mesh(
            Context& ctx,
            const MeshData& mesh,
            const MaterialData& material = {},
            Reporter rep = Reporter::silent(),
            NameConflictPolicy conflict = NameConflictPolicy::Error
        );

        /// 从 alib0::Entry 加载模型（自动识别 .glb / .gltf 2.0 与 .obj；默认自动重命名冲突材质/网格）
        bool load(
            Context& ctx,
            const alib0::Entry& entry,
            Reporter rep = Reporter::silent(),
            NameConflictPolicy conflict = NameConflictPolicy::AutoRename
        );

        void destroy() noexcept;

        [[nodiscard]] bool valid() const noexcept;
        [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

        [[nodiscard]] std::string_view name() const noexcept;
        [[nodiscard]] std::span<const MeshId> meshes() const noexcept;
        [[nodiscard]] std::span<const MaterialId> materials() const noexcept;
        [[nodiscard]] std::span<const ModelNode> nodes() const noexcept;

        [[nodiscard]] usize mesh_count() const noexcept { return meshes().size(); }
        [[nodiscard]] usize material_count() const noexcept { return materials().size(); }
        [[nodiscard]] usize node_count() const noexcept { return nodes().size(); }

        /// 零递归迭代展开节点树至目标 Scene（自动挂载 Tag / Transform / Parent / Renderable / MaterialParams，并级联更新一次 world_matrix）
        std::vector<Scene::Entity> instantiate(
            Scene& scene,
            Scene::Entity root_parent = Scene::Entity::null(),
            Reporter rep = Reporter::silent()
        ) const;

    private:
        std::shared_ptr<internal::ModelState> m_state {};
    };

    /// 直接从 glTF 2.0（.glb / .gltf）或 .obj 加载并返回一个填充好完整 ECS 节点树、Parent 层级与 Renderable 的 age0::Scene
    [[nodiscard]] std::optional<Scene> load_gltf_scene(
        Context& ctx,
        const alib0::Entry& entry,
        Reporter rep = Reporter::silent(),
        NameConflictPolicy conflict = NameConflictPolicy::AutoRename
    );

} // namespace age0
