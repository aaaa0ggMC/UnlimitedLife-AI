#include "internal/context_state.h"

#include <algorithm>
#include <cstring>
#include <string>

namespace age0 {

// ==================== Context Mesh / Material 注册表 ====================

MeshId Context::register_mesh(const MeshData& mesh, Reporter rep, NameConflictPolicy conflict) {
    if (!m_state) {
        rep.report(ErrorAge::NotInitialized, "Context::register_mesh requires a valid age0::Context");
        return kInvalidMeshId;
    }
    if (mesh.vertices.empty()) {
        rep.report(ErrorAge::InvalidArgument, "Context::register_mesh cannot register empty mesh '{}'", mesh.name);
        return kInvalidMeshId;
    }
    if (mesh.vertices.size() > std::numeric_limits<u32>::max() ||
        mesh.indices.size() > std::numeric_limits<u32>::max()) {
        rep.report(ErrorAge::InvalidArgument, "Context::register_mesh vertex/index count exceeds u32 limit for mesh '{}'", mesh.name);
        return kInvalidMeshId;
    }
    const usize vtx_count = mesh.vertices.size();
    for (usize i = 0; i < mesh.indices.size(); ++i) {
        if (static_cast<usize>(mesh.indices[i]) >= vtx_count) {
            rep.report(ErrorAge::InvalidArgument, "Context::register_mesh index[{}] ({}) out of range [0, {}) for mesh '{}'", i, mesh.indices[i], vtx_count, mesh.name);
            return kInvalidMeshId;
        }
    }
    for (usize i = 0; i < mesh.submeshes.size(); ++i) {
        const auto& sm = mesh.submeshes[i];
        if (static_cast<usize>(sm.index_offset) > mesh.indices.size() ||
            static_cast<usize>(sm.index_count) > mesh.indices.size() - static_cast<usize>(sm.index_offset)) {
            rep.report(ErrorAge::InvalidArgument, "Context::register_mesh submesh[{}] range [{}, +{}) exceeds index count ({}) for mesh '{}'", i, sm.index_offset, sm.index_count, mesh.indices.size(), mesh.name);
            return kInvalidMeshId;
        }
    }

    // 先确保 Device 就绪（若首次调用在多线程前或加锁保护初始化）
    {
        std::lock_guard lock(m_state->resource_mutex);
        if (!m_state->ensure_device(nullptr, rep)) {
            return kInvalidMeshId;
        }
    }

    // 先在锁外完成 GPU 缓冲创建与 Per-TID Staging 分块上传，避免持锁阻塞其他线程
    internal::MeshRecord rec {};
    rec.vertex_count = static_cast<u32>(mesh.vertices.size());
    rec.index_count  = static_cast<u32>(mesh.indices.size());
    rec.submeshes    = mesh.submeshes;
    rec.aabb_min     = mesh.aabb_min;
    rec.aabb_max     = mesh.aabb_max;
    if (rec.submeshes.empty() && rec.index_count > 0) {
        rec.submeshes.push_back(SubMesh { 0, rec.index_count, kInvalidMaterialId });
    }

    const VkDeviceSize vb_bytes = static_cast<VkDeviceSize>(mesh.vertices.size()) * sizeof(MeshVertex);
    if (!rec.vertex_buffer.create(m_state->device, ave0::BufferCreateInfo {
            .size         = vb_bytes,
            .usage        = ave0::BufferUsage::Vertex | ave0::BufferUsage::TransferDst,
            .memory_usage = ave0::MemoryUsage::GpuOnly
        }, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to allocate GPU vertex buffer for mesh '{}'", mesh.name);
        return kInvalidMeshId;
    }
    if (!m_state->upload_buffer_mt(mesh.vertices.data(), vb_bytes, rec.vertex_buffer, 0, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to upload vertex buffer for mesh '{}'", mesh.name);
        return kInvalidMeshId;
    }

    if (!mesh.indices.empty()) {
        const VkDeviceSize ib_bytes = static_cast<VkDeviceSize>(mesh.indices.size()) * sizeof(u32);
        if (!rec.index_buffer.create(m_state->device, ave0::BufferCreateInfo {
                .size         = ib_bytes,
                .usage        = ave0::BufferUsage::Index | ave0::BufferUsage::TransferDst,
                .memory_usage = ave0::MemoryUsage::GpuOnly
            }, rep)) {
            rep.report(ErrorAge::BackendInitFailed, "Failed to allocate GPU index buffer for mesh '{}'", mesh.name);
            return kInvalidMeshId;
        }
        if (!m_state->upload_buffer_mt(mesh.indices.data(), ib_bytes, rec.index_buffer, 0, rep)) {
            rep.report(ErrorAge::BackendInitFailed, "Failed to upload index buffer for mesh '{}'", mesh.name);
            return kInvalidMeshId;
        }
    }

    std::lock_guard lock(m_state->resource_mutex);
    std::string final_name = mesh.name;
    if (!final_name.empty()) {
        if (const auto it = m_state->mesh_by_name.find(final_name); it != m_state->mesh_by_name.end()) {
            if (conflict == NameConflictPolicy::ReuseExisting) {
                return it->second;
            }
            if (conflict == NameConflictPolicy::Error) {
                rep.report(ErrorAge::AlreadyCreated, "Mesh name '{}' is already registered in Context", final_name);
                return kInvalidMeshId;
            }
            u32 suffix = 2;
            do {
                final_name = mesh.name + "#" + std::to_string(suffix++);
            } while (m_state->mesh_by_name.find(final_name) != m_state->mesh_by_name.end());
        }
    }

    const MeshId id = m_state->next_mesh_id++;
    rec.id   = id;
    rec.name = std::move(final_name);
    if (!rec.name.empty()) {
        m_state->mesh_by_name[rec.name] = id;
    }
    m_state->meshes.emplace(id, std::move(rec));
    return id;
}

MaterialId Context::register_material(const MaterialData& material, Reporter rep, NameConflictPolicy conflict) {
    if (!m_state) {
        rep.report(ErrorAge::NotInitialized, "Context::register_material requires a valid age0::Context");
        return kInvalidMaterialId;
    }

    std::lock_guard lock(m_state->resource_mutex);
    MaterialData stored = material;
    if (!stored.name.empty()) {
        if (const auto it = m_state->material_by_name.find(stored.name); it != m_state->material_by_name.end()) {
            if (conflict == NameConflictPolicy::ReuseExisting) {
                return it->second;
            }
            if (conflict == NameConflictPolicy::Error) {
                rep.report(ErrorAge::AlreadyCreated, "Material name '{}' is already registered in Context", stored.name);
                return kInvalidMaterialId;
            }
            u32 suffix = 2;
            do {
                stored.name = material.name + "#" + std::to_string(suffix++);
            } while (m_state->material_by_name.find(stored.name) != m_state->material_by_name.end());
        }
    }

    const MaterialId id = m_state->next_material_id++;
    if (!stored.name.empty()) {
        m_state->material_by_name[stored.name] = id;
    }
    m_state->materials.emplace(id, internal::MaterialRecord { .id = id, .data = std::move(stored) });
    return id;
}

MeshId Context::find_mesh(std::string_view name) const noexcept {
    if (!m_state || name.empty()) return kInvalidMeshId;
    std::lock_guard lock(m_state->resource_mutex);
    const auto it = m_state->mesh_by_name.find(name);
    return (it != m_state->mesh_by_name.end()) ? it->second : kInvalidMeshId;
}

MaterialId Context::find_material(std::string_view name) const noexcept {
    if (!m_state || name.empty()) return kInvalidMaterialId;
    std::lock_guard lock(m_state->resource_mutex);
    const auto it = m_state->material_by_name.find(name);
    return (it != m_state->material_by_name.end()) ? it->second : kInvalidMaterialId;
}

const MaterialData* Context::get_material(MaterialId id) const noexcept {
    if (!m_state || id == kInvalidMaterialId) return nullptr;
    std::lock_guard lock(m_state->resource_mutex);
    const auto it = m_state->materials.find(id);
    return (it != m_state->materials.end()) ? &it->second.data : nullptr;
}

MeshInfo Context::mesh_info(MeshId id) const noexcept {
    MeshInfo info {};
    if (!m_state || id == kInvalidMeshId) return info;
    std::lock_guard lock(m_state->resource_mutex);
    const auto it = m_state->meshes.find(id);
    if (it == m_state->meshes.end()) return info;
    info.aabb_min     = it->second.aabb_min;
    info.aabb_max     = it->second.aabb_max;
    info.vertex_count = it->second.vertex_count;
    info.index_count  = it->second.index_count;
    info.valid        = true;
    return info;
}

ShaderId Context::register_shader(
    std::string_view name,
    ShaderVariantResolver resolver,
    Reporter rep,
    NameConflictPolicy conflict
) {
    if (!m_state) {
        rep.report(ErrorAge::NotInitialized, "Context::register_shader requires a valid age0::Context");
        return kInvalidShaderId;
    }
    if (!resolver) {
        rep.report(ErrorAge::InvalidArgument, "Context::register_shader requires a non-empty resolver hook");
        return kInvalidShaderId;
    }

    std::lock_guard lock(m_state->resource_mutex);
    std::string final_name(name);
    if (!final_name.empty()) {
        if (const auto it = m_state->shader_by_name.find(final_name); it != m_state->shader_by_name.end()) {
            if (conflict == NameConflictPolicy::ReuseExisting) {
                return it->second;
            }
            if (conflict == NameConflictPolicy::Error) {
                rep.report(ErrorAge::AlreadyCreated, "Shader name '{}' is already registered in Context", final_name);
                return kInvalidShaderId;
            }
            u32 suffix = 2;
            do {
                final_name = std::string(name) + "#" + std::to_string(suffix++);
            } while (m_state->shader_by_name.find(final_name) != m_state->shader_by_name.end());
        }
    }

    const ShaderId id = m_state->next_shader_id++;
    if (!final_name.empty()) {
        m_state->shader_by_name[final_name] = id;
    }
    m_state->shaders.emplace(id, internal::ShaderRecord {
        .id       = id,
        .name     = std::move(final_name),
        .resolver = std::move(resolver)
    });
    return id;
}

bool Context::set_shader_resolver(ShaderId id, ShaderVariantResolver resolver, Reporter rep) {
    if (!m_state) {
        rep.report(ErrorAge::NotInitialized, "Context::set_shader_resolver requires a valid age0::Context");
        return false;
    }
    if (id == kInvalidShaderId) {
        rep.report(ErrorAge::InvalidArgument, "Context::set_shader_resolver received kInvalidShaderId");
        return false;
    }

    bool need_wait_idle = false;
    {
        std::lock_guard lock(m_state->resource_mutex);
        if (auto it = m_state->shaders.find(id); it != m_state->shaders.end()) {
            it->second.resolver = std::move(resolver);
        } else if (id == kBuiltinObjectShaderId) {
            m_state->shaders.emplace(id, internal::ShaderRecord {
                .id       = id,
                .name     = "age0:builtin_object",
                .resolver = std::move(resolver)
            });
        } else {
            rep.report(ErrorAge::InvalidArgument, "Context::set_shader_resolver: unknown ShaderId {}", id);
            return false;
        }

        // 若仍有 RenderTarget 正在录制，禁止 wait_idle 或立即销毁，改为移入 retired_object_pipelines 延迟释放
        if (m_state->active_recording_targets.load(std::memory_order_acquire) > 0u) {
            auto& pipes = m_state->object_pipelines;
            for (auto it = pipes.begin(); it != pipes.end(); ) {
                if (it->key.shader_id == id) {
                    m_state->retired_object_pipelines.push_back(std::move(*it));
                    it = pipes.erase(it);
                } else {
                    ++it;
                }
            }
            return true;
        }
        need_wait_idle = m_state->device.valid();
    }

    // 失效该 ShaderId 的旧缓存管线，下次绘制时按新钩子懒加载编译
    if (need_wait_idle) {
        std::lock_guard lock(m_state->queue_mutex);
        (void)m_state->device.wait_idle();
    }
    {
        std::lock_guard lock(m_state->resource_mutex);
        if (m_state->active_recording_targets.load(std::memory_order_acquire) > 0u) {
            auto& pipes = m_state->object_pipelines;
            for (auto it = pipes.begin(); it != pipes.end(); ) {
                if (it->key.shader_id == id) {
                    m_state->retired_object_pipelines.push_back(std::move(*it));
                    it = pipes.erase(it);
                } else {
                    ++it;
                }
            }
        } else {
            std::erase_if(m_state->object_pipelines, [id](const internal::ObjectPipelineEntry& entry) {
                return entry.key.shader_id == id;
            });
        }
    }
    return true;
}

ShaderId Context::find_shader(std::string_view name) const noexcept {
    if (!m_state || name.empty()) return kInvalidShaderId;
    if (name == "age0:builtin_object") return kBuiltinObjectShaderId;
    if (name == "age0:builtin_text")   return kBuiltinTextShaderId;
    std::lock_guard lock(m_state->resource_mutex);
    const auto it = m_state->shader_by_name.find(name);
    return (it != m_state->shader_by_name.end()) ? it->second : kInvalidShaderId;
}

usize Context::cached_object_pipeline_count() const noexcept {
    return m_state ? m_state->object_pipelines.size() : 0;
}


} // namespace age0
