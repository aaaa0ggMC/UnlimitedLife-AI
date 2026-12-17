#include "internal/context_state.h"
#include "internal/resource_jobs.h"

#include <ave0/image/pixels.h>
#include <algorithm>
#include <cstring>
#include <string>

namespace age0 {

// ==================== Context 网格、材质与纹理注册表 ====================

MeshId Context::register_mesh(const MeshData& mesh, Reporter rep, NameConflictPolicy conflict) {
    return publish_mesh(mesh, rep, conflict, {});
}

MeshId Context::publish_mesh(const MeshData& mesh, Reporter rep, NameConflictPolicy conflict, MeshId replace) {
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

    // 加锁查询名称，上传完成后 publish 会再次处理并发同名注册。
    {
        std::lock_guard lock(m_state->resource_mutex);
        if (replace == MeshId{} && conflict == NameConflictPolicy::ReuseExisting) {
            if (auto id = m_state->meshes.find(mesh.name); id != MeshId{}) return id;
        }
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
    }

    const internal::ContextState::BufferUpload uploads[] {
        {std::as_bytes(std::span(mesh.vertices)), rec.vertex_buffer},
        {std::as_bytes(std::span(mesh.indices)), rec.index_buffer}
    };
    if (!m_state->upload_chunks(uploads, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "Failed to upload mesh '{}'", mesh.name);
        return kInvalidMeshId;
    }

    std::lock_guard lock(m_state->resource_mutex);
    rec.name = mesh.name;
    return m_state->meshes.publish(std::move(rec), conflict, rep, replace);
}

MaterialId Context::register_material(const MaterialData& material, Reporter rep, NameConflictPolicy conflict) {
    if (!m_state) {
        rep.report(ErrorAge::NotInitialized, "Material registration needs a Context");
        return {};
    }
    std::lock_guard lock(m_state->resource_mutex);
    return m_state->materials.publish(material, conflict, rep);
}

MeshId Context::find_mesh(std::string_view name) const noexcept {
    if (!m_state) return {};
    std::lock_guard lock(m_state->resource_mutex);
    return m_state->meshes.find(name);
}

bool Context::unload_mesh(MeshId id) noexcept {
    if (!m_state) return false;
    std::lock_guard lock(m_state->resource_mutex);
    return m_state->meshes.erase(id);
}

bool Context::reload_mesh(MeshId id, const MeshData& data, Reporter rep) {
    if (!m_state || id == MeshId{}) {
        rep.report(ErrorAge::InvalidArgument, "Invalid mesh reload target");
        return false;
    }
    return publish_mesh(data, rep, NameConflictPolicy::Error, id) == id;
}

MaterialId Context::find_material(std::string_view name) const noexcept {
    if (!m_state) return {};
    std::lock_guard lock(m_state->resource_mutex);
    return m_state->materials.find(name);
}

bool Context::unload_material(MaterialId id) noexcept {
    if (!m_state) return false;
    std::lock_guard lock(m_state->resource_mutex);
    return m_state->materials.erase(id);
}

bool Context::reload_material(MaterialId id, const MaterialData& data, Reporter rep) {
    if (!m_state || id == MaterialId{}) {
        rep.report(ErrorAge::InvalidArgument, "Invalid material reload target");
        return false;
    }
    std::lock_guard lock(m_state->resource_mutex);
    return m_state->materials.publish(data, NameConflictPolicy::Error, rep, id) == id;
}

TextureId Context::find_texture(std::string_view name) const noexcept {
    if (!m_state) return {};
    std::lock_guard lock(m_state->resource_mutex);
    return m_state->textures.find(name);
}

bool Context::unload_texture(TextureId id) noexcept {
    if (!m_state) return false;
    std::lock_guard lock(m_state->resource_mutex);
    return m_state->textures.erase(id);
}

bool Context::reload_texture(TextureId id, const TextureData& data, Reporter rep) {
    if (!m_state || id == TextureId{}) {
        rep.report(ErrorAge::InvalidArgument, "Invalid texture reload target");
        return false;
    }
    return publish_texture(data, rep, NameConflictPolicy::Error, id) == id;
}

std::shared_ptr<const MaterialData> Context::material_snapshot(MaterialId id) const noexcept {
    if (!m_state) return {};
    std::lock_guard lock(m_state->resource_mutex);
    return m_state->materials.get(id);
}

const MaterialData* Context::get_material(MaterialId id) const noexcept {
    return material_snapshot(id).get();
}

MeshInfo Context::mesh_info(MeshId id) const noexcept {
    if (!m_state) return {};
    std::lock_guard lock(m_state->resource_mutex);
    auto mesh = m_state->meshes.get(id);
    if (!mesh) return {};
    return {mesh->aabb_min, mesh->aabb_max, mesh->vertex_count, mesh->index_count, true};
}

TextureInfo Context::texture_info(TextureId id) const noexcept {
    if (!m_state) return {};
    std::lock_guard lock(m_state->resource_mutex);
    auto texture = m_state->textures.get(id);
    return texture ? texture->info : TextureInfo{};
}

TextureId Context::register_texture(const TextureData& data, Reporter rep, NameConflictPolicy policy) {
    return publish_texture(data, rep, policy, {});
}

TextureId Context::publish_texture(const TextureData& data, Reporter rep, NameConflictPolicy policy, TextureId replace) {
    if (!m_state || !data.width || !data.height || data.rgba.size() % 4 ||
        data.rgba.size() / 4 != u64{data.width} * data.height) {
        rep.report(ErrorAge::InvalidArgument, "Texture upload requires a Context and tightly packed RGBA8 data");
        return {};
    }
    {
        std::lock_guard lock(m_state->resource_mutex);
        if (replace == TextureId{} && policy == NameConflictPolicy::ReuseExisting) {
            if (auto id = m_state->textures.find(data.name); id != TextureId{}) return id;
        }
        if (!m_state->ensure_device(nullptr, rep)) return {};
    }
    internal::TextureRecord rec;
    rec.name = data.name;
    rec.info = {data.width, data.height, data.srgb, true};
    if (!rec.image.create(m_state->device, {
            .width = data.width, .height = data.height,
            .format = data.srgb ? ave0::Format::R8G8B8A8Srgb : ave0::Format::R8G8B8A8Unorm
        }, rep) || !rec.sampler.create(m_state->device, {}, rep)) return {};
    if (!m_state->upload_chunks({}, rep, &rec.image, data.rgba)) return {};
    std::lock_guard lock(m_state->resource_mutex);
    return m_state->textures.publish(std::move(rec), policy, rep, replace);
}

std::future<MeshId> Context::upload_mesh_async(MeshData mesh) {
    return internal::ResourceJobs::instance().submit([state = m_state, mesh = std::move(mesh)] {
        Context ctx;
        ctx.m_state = state;
        return ctx.register_mesh(mesh);
    });
}

std::future<TextureId> Context::load_texture_async(std::string name, std::vector<u8> encoded,
                                                   TextureId replace, bool srgb) {
    return internal::ResourceJobs::instance().submit([state = m_state, name = std::move(name),
                                          bytes = std::move(encoded), replace, srgb] {
        if (!state || bytes.empty()) return TextureId{};
        auto entry = alib0::load_entry_from_memory_view(std::as_bytes(std::span(bytes)), name);
        Context ctx;
        ctx.m_state = state;
        return ctx.decode_texture(name, entry, replace, srgb);
    });
}

std::future<TextureId> Context::load_texture_file_async(std::string name, std::string path,
                                                        TextureId replace, bool srgb) {
    return internal::ResourceJobs::instance().submit([state = m_state, name = std::move(name),
                                          path = std::move(path), replace, srgb] {
        Context ctx;
        ctx.m_state = state;
        return ctx.decode_texture(name, alib0::load_entry(path, Reporter::silent()), replace, srgb);
    });
}

TextureId Context::decode_texture(std::string name, const alib0::Entry& entry, TextureId replace, bool srgb) {
    if (!m_state) return {};
    auto pixels = ave0::Pixels::load(entry.open(alib0::IOOpenOptions{}, Reporter::silent()), 4);
    if (pixels.empty()) return {};
    TextureData data {std::move(name), pixels.width(), pixels.height(),
                      {pixels.span().begin(), pixels.span().end()}, srgb};
    return publish_texture(data, Reporter::silent(), NameConflictPolicy::Error, replace);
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

        ++m_state->pipeline_revision;
        std::erase_if(m_state->object_pipelines, [id](const auto& entry) {
            return entry->key.shader_id == id;
        });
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
    if (!m_state) return 0;
    std::lock_guard lock(m_state->resource_mutex);
    return m_state->object_pipelines.size();
}


} // namespace age0
