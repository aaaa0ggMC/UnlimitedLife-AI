#include "internal/gltf_loader.h"
#include "internal/state_access.h"

#include <age0/model.h>
#include <age0/scene.h>
#include <ave0/shape.h>

#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace age0 {

namespace {

    RenderQueue queue_from_alpha_mode(AlphaMode mode) noexcept {
        switch (mode) {
        case AlphaMode::Opaque: return RenderQueue::Opaque;
        case AlphaMode::Mask:   return RenderQueue::AlphaTest;
        case AlphaMode::Blend:  return RenderQueue::Transparent;
        }
        return RenderQueue::Opaque;
    }

} // namespace

// ==================== Model ====================

Model::~Model() {
    destroy();
}

Model::Model(Model&& other) noexcept = default;
Model& Model::operator=(Model&& other) noexcept = default;

bool Model::create_from_mesh(Context& ctx, const MeshData& mesh, const MaterialData& material, Reporter rep, NameConflictPolicy conflict) {
    if (!ctx.valid()) {
        rep.report(ErrorAge::NotInitialized, "Model::create_from_mesh requires a valid age0::Context");
        return false;
    }

    destroy();
    auto st = std::make_shared<internal::ModelState>();
    st->ctx  = internal::StateAccess::get(ctx);
    st->name = mesh.name.empty() ? "Model" : mesh.name;

    const bool mat_existed = conflict == NameConflictPolicy::ReuseExisting &&
                             !material.name.empty() && ctx.find_material(material.name) != kInvalidMaterialId;
    const MaterialId mat_id = ctx.register_material(material, rep, conflict);
    if (mat_id == kInvalidMaterialId) return false;
    struct Rollback {
        Context& ctx;
        MaterialId material;
        bool own_material;
        MeshId mesh {};
        bool own_mesh {};
        bool committed {};
        ~Rollback() {
            if (committed) return;
            if (own_mesh && mesh != kInvalidMeshId) ctx.unload_mesh(mesh);
            if (own_material && material != kInvalidMaterialId) ctx.unload_material(material);
        }
    } rollback {ctx, mat_id, !mat_existed};
    st->materials.push_back(mat_id);

    MeshData copy = mesh;
    if (copy.submeshes.empty() && !copy.indices.empty()) {
        copy.submeshes.push_back(SubMesh { 0, static_cast<u32>(copy.indices.size()), mat_id });
    } else {
        for (auto& sm : copy.submeshes) {
            if (sm.material == kInvalidMaterialId) sm.material = mat_id;
        }
    }

    const bool mesh_existed = conflict == NameConflictPolicy::ReuseExisting &&
                              !copy.name.empty() && ctx.find_mesh(copy.name) != kInvalidMeshId;
    const MeshId mesh_id = ctx.register_mesh(copy, rep, conflict);
    if (mesh_id == kInvalidMeshId) return false;
    rollback.mesh = mesh_id;
    rollback.own_mesh = !mesh_existed;
    st->meshes.push_back(mesh_id);

    ModelNode root {};
    root.name       = st->name;
    root.parent     = -1;
    root.mesh_index = 0;
    st->nodes.push_back(std::move(root));

    rollback.committed = true;
    m_state = std::move(st);
    return true;
}

bool Model::load(Context& ctx, const alib0::Entry& entry, Reporter rep, NameConflictPolicy conflict) {
    if (!ctx.valid()) {
        rep.report(ErrorAge::NotInitialized, "Model::load requires a valid age0::Context");
        return false;
    }

    auto io = entry.open();
    auto raw_opt = io.read_all_bytes(rep);
    if (!raw_opt.has_value() || raw_opt->empty()) {
        rep.report(ErrorAge::InvalidArgument, "Model::load failed to read entry '{}'", entry.path());
        return false;
    }

    const auto* bytes = reinterpret_cast<const u8*>(raw_opt->data());
    const usize byte_len = raw_opt->size();

    destroy();
    auto st = std::make_shared<internal::ModelState>();
    st->ctx = internal::StateAccess::get(ctx);

    const std::string path_str(entry.is_disk() ? entry.native_path() : entry.path());
    std::filesystem::path fs_path(path_str);
    st->name = fs_path.stem().empty() ? "Model" : fs_path.stem().string();
    const std::string base_dir = entry.is_memory() ? std::string{} : fs_path.parent_path().string();
    const alib0::Entry parent_dir = entry.parent();
    const alib0::Entry* parent_ptr = parent_dir.valid() ? &parent_dir : nullptr;

    // 1. 检测 GLB 二进制魔数 "glTF" (0x46546C67)
    if (byte_len >= 12 && bytes[0] == 'g' && bytes[1] == 'l' && bytes[2] == 'T' && bytes[3] == 'F') {
        u32 version = 0;
        u32 total_len = 0;
        std::memcpy(&version, bytes + 4, 4);
        std::memcpy(&total_len, bytes + 8, 4);
        if (version != 2 || total_len < 12 || total_len > byte_len) {
            rep.report(ErrorAge::InvalidArgument, "Unsupported or truncated GLB header (version={})", version);
            return false;
        }

        std::string_view json_chunk {};
        std::span<const u8> bin_chunk {};
        usize cursor = 12;
        while (cursor + 8 <= total_len) {
            u32 chunk_len = 0;
            u32 chunk_type = 0;
            std::memcpy(&chunk_len, bytes + cursor, 4);
            std::memcpy(&chunk_type, bytes + cursor + 4, 4);
            cursor += 8;
            if (chunk_len > total_len - cursor) {
                rep.report(ErrorAge::InvalidArgument, "Truncated GLB chunk (chunk_len={}, remaining={})", chunk_len, total_len - cursor);
                return false;
            }

            if (chunk_type == 0x4E4F534Au) { // "JSON"
                json_chunk = std::string_view(reinterpret_cast<const char*>(bytes + cursor), chunk_len);
            } else if (chunk_type == 0x004E4942u) { // "BIN\0"
                bin_chunk = std::span<const u8>(bytes + cursor, chunk_len);
            }
            cursor += chunk_len;
        }

        if (json_chunk.empty()) {
            rep.report(ErrorAge::InvalidArgument, "GLB missing JSON chunk");
            return false;
        }

        if (!internal::parse_gltf_json_and_buffers(ctx, json_chunk, bin_chunk, parent_ptr, base_dir, st->name, *st, conflict, rep)) {
            return false;
        }
        m_state = std::move(st);
        return true;
    }

    // 2. 检测文本 glTF JSON（以 '{' 开头，允许前导空白）
    usize first_non_ws = 0;
    while (first_non_ws < byte_len &&
           (bytes[first_non_ws] == ' ' || bytes[first_non_ws] == '\t' ||
            bytes[first_non_ws] == '\r' || bytes[first_non_ws] == '\n')) {
        ++first_non_ws;
    }
    if (first_non_ws < byte_len && bytes[first_non_ws] == '{') {
        const std::string_view json_sv(reinterpret_cast<const char*>(bytes), byte_len);
        if (!internal::parse_gltf_json_and_buffers(ctx, json_sv, {}, parent_ptr, base_dir, st->name, *st, conflict, rep)) {
            return false;
        }
        m_state = std::move(st);
        return true;
    }

    // 3. 回退 OBJ / STL 解析（借助 ave0::ShapeLoader）
    auto obj_io = alib0::load_entry_from_memory_view(
        std::span<const std::byte>(raw_opt->data(), raw_opt->size()),
        path_str
    ).open();
    auto shape_opt = ave0::ShapeLoader::load(obj_io, ave0::ShapeFormat::Auto, {}, rep);
    if (!shape_opt.has_value() || shape_opt->empty()) {
        rep.report(ErrorAge::InvalidArgument, "Model::load failed to parse '{}' as glTF/GLB/OBJ/STL", path_str);
        return false;
    }
    const auto& shape = *shape_opt;

    MeshData md {};
    md.name = st->name;
    md.vertices.reserve(shape.vertices.size());
    for (const auto& sv : shape.vertices) {
        md.vertices.push_back(MeshVertex {
            .position = sv.position,
            .normal   = sv.normal,
            .uv       = sv.uv,
            .tangent  = { 1.0f, 0.0f, 0.0f, 1.0f }
        });
    }
    md.indices = shape.indices;
    md.recompute_bounds();

    MaterialData default_mat {};
    default_mat.name = st->name + "_material";
    return create_from_mesh(ctx, md, default_mat, rep, conflict);
}

void Model::destroy() noexcept {
    m_state.reset();
}

bool Model::valid() const noexcept {
    return m_state != nullptr && !m_state->nodes.empty();
}

std::string_view Model::name() const noexcept {
    return m_state ? std::string_view(m_state->name) : std::string_view{};
}

std::span<const MeshId> Model::meshes() const noexcept {
    return m_state ? std::span<const MeshId>(m_state->meshes) : std::span<const MeshId>{};
}

std::span<const MaterialId> Model::materials() const noexcept {
    return m_state ? std::span<const MaterialId>(m_state->materials) : std::span<const MaterialId>{};
}

std::span<const ModelNode> Model::nodes() const noexcept {
    return m_state ? std::span<const ModelNode>(m_state->nodes) : std::span<const ModelNode>{};
}

std::vector<Scene::Entity> Model::instantiate(Scene& scene, Scene::Entity root_parent, Reporter rep) const {
    std::vector<Scene::Entity> created;
    if (!valid() || !scene.valid()) return created;

    if (internal::StateAccess::context_of(scene) != m_state->ctx) {
        rep.report(ErrorAge::InvalidArgument, "Cannot instantiate a model in a different Context");
        return {};
    }
    const auto& nodes = m_state->nodes;
    created.resize(nodes.size(), Scene::Entity::null());

    // 在 resource_mutex 保护下先一次性快照所有引用 Mesh / Material 的只读信息，避免持锁操作 ECS 或无锁并发读 HashMap
    struct ResolvedMeshMaterial {
        MeshId       mesh_id { kInvalidMeshId };
        MaterialId   mat_id  { kInvalidMaterialId };
        bool         has_mat { false };
        MaterialData mat_data {};
    };
    std::vector<ResolvedMeshMaterial> resolved(m_state->meshes.size());
    if (m_state->ctx) {
        std::lock_guard lock(m_state->ctx->resource_mutex);
        for (usize i = 0; i < m_state->meshes.size(); ++i) {
            const MeshId mesh_id = m_state->meshes[i];
            resolved[i].mesh_id = mesh_id;
            if (const auto it = m_state->ctx->meshes.get(mesh_id)) {
                if (!it->submeshes.empty()) {
                    resolved[i].mat_id = it->submeshes[0].material;
                }
            } else {
                rep.report(ErrorAge::InvalidArgument, "Cannot instantiate a model with an unloaded mesh");
                return {};
            }
            if (resolved[i].mat_id != kInvalidMaterialId) {
                if (const auto mit = m_state->ctx->materials.get(resolved[i].mat_id)) {
                    resolved[i].has_mat  = true;
                    resolved[i].mat_data = *mit;
                }
            }
        }
    }

    // 1. 迭代创建所有节点实体并挂载 Tag / Transform / Renderable / MaterialParams
    for (usize i = 0; i < nodes.size(); ++i) {
        const auto& n = nodes[i];
        const auto e = scene.create_entity();
        created[i] = e;

        (void)scene.add<Tag>(e, Tag { .name = n.name });

        auto tf = scene.add<Transform>(e);
        tf->position = n.translation;
        tf->rotation = n.rotation;
        tf->scale    = n.scale;
        tf->dm_mark();

        if (n.mesh_index.has_value() && *n.mesh_index < resolved.size()) {
            const auto& rm = resolved[*n.mesh_index];
            auto ren = scene.add<Renderable>(e);
            ren->mesh     = rm.mesh_id;
            ren->material = rm.mat_id;
            ren->visible  = true;

            if (rm.has_mat) {
                const auto& md = rm.mat_data;
                ren->queue = queue_from_alpha_mode(md.alpha_mode);
                ren->tint  = md.base_color;

                auto mp = scene.add<MaterialParams>(e);
                mp->base_color = md.base_color;
                mp->emissive   = md.emissive;
                mp->metallic   = md.metallic;
                mp->roughness  = md.roughness;
                mp->albedo_map = md.albedo_texture;
                mp->normal_map = md.normal_texture;
            }
        }
    }

    // 2. 迭代挂载 Parent 层级关系（自动缓存父级 Transform* 指针与 Children）
    for (usize i = 0; i < nodes.size(); ++i) {
        const i32 p_idx = nodes[i].parent;
        if (p_idx >= 0 && static_cast<usize>(p_idx) < created.size()) {
            (void)scene.set_parent(created[i], created[static_cast<usize>(p_idx)], rep);
        } else if (root_parent.is_valid() && scene.is_valid(root_parent)) {
            (void)scene.set_parent(created[i], root_parent, rep);
        }
    }

    scene.update_hierarchy();
    return created;
}

std::optional<Scene> load_gltf_scene(Context& ctx, const alib0::Entry& entry, Reporter rep, NameConflictPolicy conflict) {
    Model model;
    if (!model.load(ctx, entry, rep, conflict)) {
        return std::nullopt;
    }

    Scene scene;
    if (!scene.create(ctx, SceneCreateInfo { .name = std::string(model.name()) }, rep)) {
        return std::nullopt;
    }

    (void)model.instantiate(scene, Scene::Entity::null(), rep);
    return scene;
}

} // namespace age0
