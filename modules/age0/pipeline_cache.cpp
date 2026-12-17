#include "internal/context_state.h"

#include <ave0/reflect/vertex.h>

#include <array>
#include <span>
#include <vector>

namespace age0 {

namespace {

    alignas(4) constexpr u8 kDefaultObjVertSpv[] = {
        #embed "../../assets/age0/shaders/default-object-vert.spv"
    };
    alignas(4) constexpr u8 kTexturedObjFragSpv[] = {
        #embed "../../assets/age0/shaders/textured-object-frag.spv"
    };
    alignas(4) constexpr u8 kDefaultObjFragSpv[] = {
        #embed "../../assets/age0/shaders/default-object-frag.spv"
    };

} // namespace

namespace internal {

std::shared_ptr<ObjectPipelineEntry> ContextState::get_or_create_object_pass(
    const ObjectPipelineKey& key,
    bool has_depth,
    Reporter rep
) {
    if (!ensure_device(nullptr, rep)) {
        return nullptr;
    }

    ShaderVariantResolver resolver {};
    u64 revision;
    {
        std::lock_guard lock(resource_mutex);
        revision = pipeline_revision;
        for (auto& entry : object_pipelines)
            if (entry->key == key) return entry;
        if (const auto it = shaders.find(key.shader_id); it != shaders.end()) {
            resolver = it->second.resolver;
        }
    }

    std::optional<ShaderVariantData> variant {};
    if (resolver) {
        const ShaderSpec spec {
            .shader_id       = key.shader_id,
            .lighting_mode   = key.lighting_mode,
            .depth_test      = key.depth_test,
            .has_depth       = has_depth,
            .shadows_enabled = key.shadows_enabled
        };
        variant = resolver(spec, rep);
        if (!variant.has_value()) {
            if (key.shader_id != kBuiltinObjectShaderId) {
                rep.report(ErrorAge::RenderTargetFailed, "ShaderVariantResolver returned empty for ShaderId {}", key.shader_id);
                return nullptr;
            }
        }
    } else if (key.shader_id != kBuiltinObjectShaderId) {
        rep.report(ErrorAge::InvalidArgument, "Unknown or unregistered ShaderId {}", key.shader_id);
        return nullptr;
    }

    const bool uses_light_ubo = variant.has_value() ? variant->uses_light_ubo : true;
    const bool blend_enable   = variant.has_value() ? variant->blend_enable   : false;
    const bool double_sided   = variant.has_value() ? variant->double_sided   : true;
    const LightingMode spec_mode = (variant.has_value() && variant->override_lighting_mode.has_value())
        ? *variant->override_lighting_mode
        : key.lighting_mode;

    if (uses_light_ubo && !ensure_light_ubo_layout(rep)) {
        return nullptr;
    }

    const auto vertex_input = ave0::vertex_layout<MeshVertex>().build(rep);
    const auto push_layout  = ave0::constant_layout<RenderConstants>().build();

    ave0::GraphicsPassDesc desc {};
    desc.vertex_input = vertex_input;
    if (uses_light_ubo) {
        const auto bindings = make_cluster_light_bindings();
        desc.bindings.assign(bindings.begin(), bindings.end());
        if (key.textured)
            desc.bindings.push_back({7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr, 0});
    }
    desc.push_constants = {
        VkPushConstantRange {
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
            .offset     = 0,
            .size       = static_cast<ave0::u32>(push_layout.total_size)
        }
    };
    desc.cull_mode    = double_sided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    desc.depth_test   = key.depth_test && (key.depth_format != VK_FORMAT_UNDEFINED);
    desc.depth_write  = desc.depth_test;
    desc.blend_enable = blend_enable;

    const bool is_srgb_target =
        (key.color_format == VK_FORMAT_B8G8R8A8_SRGB) ||
        (key.color_format == VK_FORMAT_R8G8B8A8_SRGB) ||
        (key.color_format == VK_FORMAT_A8B8G8R8_SRGB_PACK32);

    struct FragSpecData {
        u32 lighting_mode;
        u32 enable_shadows;
        u32 apply_srgb_encode;
    };
    const FragSpecData spec_data {
        .lighting_mode     = static_cast<u32>(spec_mode),
        .enable_shadows    = key.shadows_enabled ? 1u : 0u,
        .apply_srgb_encode = is_srgb_target ? 0u : 1u
    };
    const std::array<VkSpecializationMapEntry, 3> spec_entries {{
        VkSpecializationMapEntry { .constantID = 0, .offset = offsetof(FragSpecData, lighting_mode),     .size = sizeof(u32) },
        VkSpecializationMapEntry { .constantID = 1, .offset = offsetof(FragSpecData, enable_shadows),    .size = sizeof(u32) },
        VkSpecializationMapEntry { .constantID = 2, .offset = offsetof(FragSpecData, apply_srgb_encode), .size = sizeof(u32) }
    }};
    const VkSpecializationInfo frag_spec {
        .mapEntryCount = static_cast<u32>(spec_entries.size()),
        .pMapEntries   = spec_entries.data(),
        .dataSize      = sizeof(FragSpecData),
        .pData         = &spec_data
    };
    desc.fragment_specialization = &frag_spec;

    if (device.using_dynamic_rendering()) {
        desc.color_format = key.color_format;
        desc.depth_format = key.depth_format;
    } else {
        desc.render_pass = key.render_pass;
    }

    const std::span<const u8> vert_bytes = (variant.has_value() && !variant->vert_spv.empty())
        ? std::span<const u8>(variant->vert_spv)
        : std::span<const u8>(kDefaultObjVertSpv);
    const std::span<const u8> frag_bytes = (variant.has_value() && !variant->frag_spv.empty())
        ? std::span<const u8>(variant->frag_spv)
        : key.textured ? std::span<const u8>(kTexturedObjFragSpv) : std::span<const u8>(kDefaultObjFragSpv);

    auto vert_io = alib0::load_entry_from_memory_view(std::as_bytes(vert_bytes), "age0:object.vert.spv").open();
    auto frag_io = alib0::load_entry_from_memory_view(std::as_bytes(frag_bytes), "age0:object.frag.spv").open();

    ave0::GraphicsPass pass {};
    if (!pass.create(device, vert_io, frag_io, desc, rep)) {
        rep.report(ErrorAge::RenderTargetFailed, "AGE0 failed to build cached 3D object pipeline (shader_id={})", key.shader_id);
        return nullptr;
    }

    auto result = std::make_shared<ObjectPipelineEntry>(ObjectPipelineEntry {
        .key            = key,
        .pass           = std::move(pass),
        .uses_light_ubo = uses_light_ubo
    });
    std::lock_guard lock(resource_mutex);
    if (revision == pipeline_revision) {
        for (auto& entry : object_pipelines)
            if (entry->key == key) return entry;
        object_pipelines.push_back(result);
    }
    return result;
}

} // namespace internal

} // namespace age0
