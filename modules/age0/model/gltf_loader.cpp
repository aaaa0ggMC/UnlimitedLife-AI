#include "../internal/gltf_loader.h"

#include <alib0/data/json.h>
#include <alib0/data/kernel.h>
#include <alib0/io.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace age0 {

namespace {

    // ==================== Base64 解码（用于 glTF data: URI 内嵌缓冲） ====================

    bool decode_base64(std::string_view input, std::vector<u8>& out) {
        static constexpr i8 kLut[128] = {
            -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
            -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
            -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
            52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
            -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
            15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
            -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
            41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1
        };

        out.clear();
        out.reserve((input.size() * 3) / 4);
        u32 val = 0;
        i32 valb = -8;
        for (unsigned char c : input) {
            if (c == '=') break;
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
            if (c >= 128 || kLut[c] == -1) return false;
            val = (val << 6) + static_cast<u32>(kLut[c]);
            valb += 6;
            if (valb >= 0) {
                out.push_back(static_cast<u8>((val >> valb) & 0xFFu));
                valb -= 8;
            }
        }
        return true;
    }

    // ==================== alib0::Data JSON 读取辅助 ====================

    const alib0::Data* obj_get(const alib0::Data& d, std::string_view key) noexcept {
        const auto* obj = d.try_object();
        if (!obj) return nullptr;
        const auto it = obj->find(key);
        if (it == obj->end()) return nullptr;
        return &it->second;
    }

    i64 data_i64(const alib0::Data* d, i64 fallback = 0) noexcept {
        if (!d) return fallback;
        if (const auto* v = d->try_value()) {
            if (auto r = v->try_to<i64>()) return *r;
            if (auto f = v->try_to<f64>()) return static_cast<i64>(*f);
        }
        return fallback;
    }

    f32 data_f32(const alib0::Data* d, f32 fallback = 0.0f) noexcept {
        if (!d) return fallback;
        if (const auto* v = d->try_value()) {
            if (auto r = v->try_to<f64>()) return static_cast<f32>(*r);
            if (auto i = v->try_to<i64>()) return static_cast<f32>(*i);
        }
        return fallback;
    }

    bool data_bool(const alib0::Data* d, bool fallback = false) noexcept {
        if (!d) return fallback;
        if (const auto* v = d->try_value()) {
            if (auto b = v->try_to<bool>()) return *b;
        }
        return fallback;
    }

    std::string_view data_str(const alib0::Data* d, std::string_view fallback = {}) noexcept {
        if (!d) return fallback;
        if (const auto* v = d->try_value()) {
            return v->as_string_view();
        }
        return fallback;
    }

    // ==================== glTF 2.0 原始结构 ====================

    enum class GltfAccessorType : u8 {
        Invalid = 0,
        Scalar,
        Vec2,
        Vec3,
        Vec4,
        Mat2,
        Mat3,
        Mat4
    };

    struct GltfBufferView {
        u32 buffer      { 0 };
        u64 byte_offset { 0 };
        u64 byte_length { 0 };
        u32 byte_stride { 0 };
    };

    struct GltfAccessor {
        i32              buffer_view    { -1 };
        u64              byte_offset    { 0 };
        u32              component_type { 0 }; // 5120..5123, 5125, 5126
        u32              count          { 0 };
        u32              num_components { 0 }; // SCALAR=1, VEC2=2, VEC3=3, VEC4=4
        GltfAccessorType type           { GltfAccessorType::Invalid };
    };

    u32 component_byte_size(u32 comp_type) noexcept {
        switch (comp_type) {
        case 5120: // BYTE
        case 5121: return 1; // UNSIGNED_BYTE
        case 5122: // SHORT
        case 5123: return 2; // UNSIGNED_SHORT
        case 5125: // UNSIGNED_INT
        case 5126: return 4; // FLOAT
        default:   return 0;
        }
    }

    GltfAccessorType parse_accessor_type(std::string_view type_str, u32& out_components) noexcept {
        if (type_str == "SCALAR") { out_components = 1;  return GltfAccessorType::Scalar; }
        if (type_str == "VEC2")   { out_components = 2;  return GltfAccessorType::Vec2; }
        if (type_str == "VEC3")   { out_components = 3;  return GltfAccessorType::Vec3; }
        if (type_str == "VEC4")   { out_components = 4;  return GltfAccessorType::Vec4; }
        if (type_str == "MAT2")   { out_components = 4;  return GltfAccessorType::Mat2; }
        if (type_str == "MAT3")   { out_components = 9;  return GltfAccessorType::Mat3; }
        if (type_str == "MAT4")   { out_components = 16; return GltfAccessorType::Mat4; }
        out_components = 0;
        return GltfAccessorType::Invalid;
    }

    const u8* accessor_elem_ptr(
        const GltfAccessor& acc,
        const std::vector<GltfBufferView>& views,
        const std::vector<std::vector<u8>>& buffers,
        u32 index,
        u32& out_elem_stride
    ) noexcept {
        if (index >= acc.count) return nullptr;
        if (acc.buffer_view < 0 || static_cast<usize>(acc.buffer_view) >= views.size()) return nullptr;
        const auto& bv = views[static_cast<usize>(acc.buffer_view)];
        if (bv.buffer >= buffers.size()) return nullptr;
        const auto& buf = buffers[bv.buffer];
        const u32 comp_sz = component_byte_size(acc.component_type);
        const u64 packed  = static_cast<u64>(comp_sz) * static_cast<u64>(acc.num_components);
        if (packed == 0) return nullptr;
        if (bv.byte_stride != 0 && static_cast<u64>(bv.byte_stride) < packed) return nullptr;
        out_elem_stride = (bv.byte_stride > 0) ? bv.byte_stride : static_cast<u32>(packed);

        // 同时校验 bufferView 与底层 buffer 双重边界（无溢出）
        if (acc.byte_offset > bv.byte_length) return nullptr;
        const u64 bv_avail = bv.byte_length - acc.byte_offset;
        if (bv_avail < packed) return nullptr;
        if (static_cast<u64>(index) > (bv_avail - packed) / static_cast<u64>(out_elem_stride)) return nullptr;

        if (bv.byte_offset > static_cast<u64>(buf.size())) return nullptr;
        if (bv.byte_length > static_cast<u64>(buf.size()) - bv.byte_offset) return nullptr;

        const u64 elem_rel = acc.byte_offset + static_cast<u64>(index) * static_cast<u64>(out_elem_stride);
        const usize offset = static_cast<usize>(bv.byte_offset + elem_rel);
        return buf.data() + offset;
    }

    u32 read_index_element(const u8* ptr, u32 comp_type) noexcept {
        switch (comp_type) {
        case 5121: return static_cast<u32>(*ptr);
        case 5123: { u16 v = 0; std::memcpy(&v, ptr, 2); return static_cast<u32>(v); }
        case 5125: { u32 v = 0; std::memcpy(&v, ptr, 4); return v; }
        default:   return 0;
        }
    }

    void read_floats(const u8* ptr, u32 comp_type, u32 n, f32* dst) noexcept {
        if (comp_type == 5126) {
            std::memcpy(dst, ptr, static_cast<usize>(n) * sizeof(f32));
            return;
        }
        for (u32 i = 0; i < n; ++i) {
            dst[i] = 0.0f;
        }
    }

    void decompose_trs(const mat4& m, vec3& out_t, quat& out_r, vec3& out_s) noexcept {
        out_t = vec3(m[3].x, m[3].y, m[3].z);
        vec3 col0(m[0].x, m[0].y, m[0].z);
        vec3 col1(m[1].x, m[1].y, m[1].z);
        vec3 col2(m[2].x, m[2].y, m[2].z);
        out_s.x = glm::length(col0);
        out_s.y = glm::length(col1);
        out_s.z = glm::length(col2);
        mat3 rot_m(1.0f);
        if (out_s.x > 1e-6f) rot_m[0] = col0 / out_s.x;
        if (out_s.y > 1e-6f) rot_m[1] = col1 / out_s.y;
        if (out_s.z > 1e-6f) rot_m[2] = col2 / out_s.z;
        out_r = glm::normalize(glm::quat_cast(rot_m));
    }

} // namespace

namespace internal {

    bool parse_gltf_json_and_buffers(
        Context& ctx,
        std::string_view json_text,
        std::span<const u8> glb_bin_chunk,
        const alib0::Entry* parent_dir,
        std::string_view base_dir,
        std::string_view model_name,
        internal::ModelState& out_state,
        NameConflictPolicy conflict,
        Reporter rep
    ) {
        struct GltfRollback {
            Context& ctx;
            std::vector<MaterialId> materials {};
            std::vector<MeshId> meshes {};
            bool committed { false };
            ~GltfRollback() noexcept {
                if (committed) return;
                for (auto it = meshes.rbegin(); it != meshes.rend(); ++it) (void)ctx.unload_mesh(*it);
                for (auto it = materials.rbegin(); it != materials.rend(); ++it) (void)ctx.unload_material(*it);
            }
        } rollback{ctx};

        alib0::Data root;
        alib0::data::JSON parser {};
        if (!parser.parse(json_text, root, rep)) {
            rep.report(ErrorAge::InvalidArgument, "glTF 2.0 JSON parse failed for '{}'", model_name);
            return false;
        }

        // 1. Buffers
        std::vector<std::vector<u8>> buffers;
        if (const auto* bufs = obj_get(root, "buffers"); bufs && bufs->is_array()) {
            const auto& arr = *bufs->try_array();
            buffers.resize(arr.size());
            for (usize i = 0; i < arr.size(); ++i) {
                const auto uri = data_str(obj_get(arr[i], "uri"));
                if (uri.empty()) {
                    if (i == 0 && !glb_bin_chunk.empty()) {
                        buffers[i].assign(glb_bin_chunk.begin(), glb_bin_chunk.end());
                    }
                } else if (uri.starts_with("data:")) {
                    const auto comma = uri.find(',');
                    if (comma == std::string_view::npos || !decode_base64(uri.substr(comma + 1), buffers[i])) {
                        rep.report(ErrorAge::InvalidArgument, "glTF 2.0 failed to decode base64 buffer URI");
                        return false;
                    }
                } else {
                    std::optional<std::pmr::vector<std::byte>> raw;
                    if (parent_dir && parent_dir->valid()) {
                        const auto& rel = (*parent_dir)(uri);
                        if (rel.valid()) {
                            raw = rel.open().read_all_bytes(rep);
                        }
                    }
                    if (!raw.has_value() && !base_dir.empty()) {
                        std::filesystem::path full_path = std::filesystem::path(base_dir) / std::filesystem::path(uri);
                        raw = alib0::load_entry(full_path.string(), rep).open().read_all_bytes(rep);
                    }
                    if (!raw.has_value()) {
                        rep.report(ErrorAge::InvalidArgument, "glTF 2.0 failed to load external buffer '{}'", uri);
                        return false;
                    }
                    buffers[i].resize(raw->size());
                    if (!raw->empty()) {
                        std::memcpy(buffers[i].data(), raw->data(), raw->size());
                    }
                }
                if (const auto* bl_field = obj_get(arr[i], "byteLength")) {
                    const i64 declared_len = data_i64(bl_field, -1);
                    if (declared_len < 0 || static_cast<u64>(declared_len) > static_cast<u64>(buffers[i].size())) {
                        rep.report(ErrorAge::InvalidArgument, "glTF 2.0 buffer[{}] byteLength ({}) exceeds actual data size ({})", i, declared_len, buffers[i].size());
                        return false;
                    }
                }
            }
        } else if (!glb_bin_chunk.empty()) {
            buffers.emplace_back(glb_bin_chunk.begin(), glb_bin_chunk.end());
        }

        // 2. BufferViews（严格校验非负、索引范围与底层 buffer 边界）
        std::vector<GltfBufferView> views;
        if (const auto* bvs = obj_get(root, "bufferViews"); bvs && bvs->is_array()) {
            const auto& arr = *bvs->try_array();
            views.reserve(arr.size());
            for (usize i = 0; i < arr.size(); ++i) {
                const auto& item = arr[i];
                if (!item.is_object()) {
                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 bufferView[{}] is not an object", i);
                    return false;
                }
                const i64 buf_idx = data_i64(obj_get(item, "buffer"), -1);
                const i64 byte_offset = data_i64(obj_get(item, "byteOffset"), 0);
                const i64 byte_length = data_i64(obj_get(item, "byteLength"), -1);
                const i64 byte_stride = data_i64(obj_get(item, "byteStride"), 0);
                if (buf_idx < 0 || static_cast<usize>(buf_idx) >= buffers.size()) {
                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 bufferView[{}] references invalid buffer {}", i, buf_idx);
                    return false;
                }
                if (byte_offset < 0 || byte_length < 0 || byte_stride < 0 ||
                    static_cast<u64>(byte_stride) > std::numeric_limits<u32>::max()) {
                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 bufferView[{}] has invalid offset/length/stride", i);
                    return false;
                }
                const u64 bo = static_cast<u64>(byte_offset);
                const u64 bl = static_cast<u64>(byte_length);
                const u64 buf_sz = static_cast<u64>(buffers[static_cast<usize>(buf_idx)].size());
                if (bo > buf_sz || bl > buf_sz - bo) {
                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 bufferView[{}] range [{}, +{}) exceeds buffer[{}] size ({})", i, bo, bl, buf_idx, buf_sz);
                    return false;
                }
                views.push_back(GltfBufferView {
                    .buffer      = static_cast<u32>(buf_idx),
                    .byte_offset = bo,
                    .byte_length = bl,
                    .byte_stride = static_cast<u32>(byte_stride)
                });
            }
        }

        // 3. Accessors（严格校验 componentType、type、stride 与 bufferView 边界）
        std::vector<GltfAccessor> accessors;
        if (const auto* accs = obj_get(root, "accessors"); accs && accs->is_array()) {
            const auto& arr = *accs->try_array();
            accessors.reserve(arr.size());
            for (usize i = 0; i < arr.size(); ++i) {
                const auto& item = arr[i];
                if (!item.is_object()) {
                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 accessor[{}] is not an object", i);
                    return false;
                }
                i32 bv_idx = -1;
                if (const auto* bv_field = obj_get(item, "bufferView")) {
                    const i64 raw_bv = data_i64(bv_field, -1);
                    if (raw_bv < 0 || static_cast<usize>(raw_bv) >= views.size()) {
                        rep.report(ErrorAge::InvalidArgument, "glTF 2.0 accessor[{}] references invalid bufferView {}", i, raw_bv);
                        return false;
                    }
                    bv_idx = static_cast<i32>(raw_bv);
                }
                const i64 byte_offset = data_i64(obj_get(item, "byteOffset"), 0);
                const i64 comp_type   = data_i64(obj_get(item, "componentType"), -1);
                const i64 count       = data_i64(obj_get(item, "count"), -1);
                if (byte_offset < 0 || comp_type < 0 ||
                    static_cast<u64>(comp_type) > std::numeric_limits<u32>::max() ||
                    count < 0 || static_cast<u64>(count) > std::numeric_limits<u32>::max()) {
                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 accessor[{}] has invalid offset/componentType/count", i);
                    return false;
                }
                const u32 ct = static_cast<u32>(comp_type);
                const u32 comp_sz = component_byte_size(ct);
                if (comp_sz == 0) {
                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 accessor[{}] has unsupported componentType {}", i, ct);
                    return false;
                }
                u32 num_comp = 0;
                const auto acc_type = parse_accessor_type(data_str(obj_get(item, "type")), num_comp);
                if (acc_type == GltfAccessorType::Invalid || num_comp == 0) {
                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 accessor[{}] has invalid or missing type", i);
                    return false;
                }
                const u64 bo = static_cast<u64>(byte_offset);
                const u32 cnt = static_cast<u32>(count);
                if (bv_idx >= 0) {
                    const auto& bv = views[static_cast<usize>(bv_idx)];
                    const u64 packed = static_cast<u64>(comp_sz) * static_cast<u64>(num_comp);
                    if (bv.byte_stride != 0 && static_cast<u64>(bv.byte_stride) < packed) {
                        rep.report(ErrorAge::InvalidArgument, "glTF 2.0 accessor[{}] packed size ({}) exceeds bufferView byteStride ({})", i, packed, bv.byte_stride);
                        return false;
                    }
                    const u64 stride = (bv.byte_stride > 0) ? static_cast<u64>(bv.byte_stride) : packed;
                    if (bo > bv.byte_length) {
                        rep.report(ErrorAge::InvalidArgument, "glTF 2.0 accessor[{}] byteOffset ({}) exceeds bufferView byteLength ({})", i, bo, bv.byte_length);
                        return false;
                    }
                    if (cnt > 0) {
                        const u64 avail = bv.byte_length - bo;
                        if (avail < packed || static_cast<u64>(cnt - 1) > (avail - packed) / stride) {
                            rep.report(ErrorAge::InvalidArgument, "glTF 2.0 accessor[{}] exceeds bufferView[{}] byteLength ({})", i, bv_idx, bv.byte_length);
                            return false;
                        }
                    }
                }
                accessors.push_back(GltfAccessor {
                    .buffer_view    = bv_idx,
                    .byte_offset    = bo,
                    .component_type = ct,
                    .count          = cnt,
                    .num_components = num_comp,
                    .type           = acc_type
                });
            }
        }

        // 4. Materials（自动注册至 Context，名称冲突通过 rep 报错）
        if (const auto* mats = obj_get(root, "materials"); mats && mats->is_array()) {
            const auto& arr = *mats->try_array();
            out_state.materials.reserve(arr.size());
            for (usize i = 0; i < arr.size(); ++i) {
                const auto& m = arr[i];
                MaterialData md {};
                md.name         = std::string(data_str(obj_get(m, "name")));
                md.double_sided = data_bool(obj_get(m, "doubleSided"), false);
                md.alpha_cutoff = data_f32(obj_get(m, "alphaCutoff"), 0.5f);

                const auto am = data_str(obj_get(m, "alphaMode"), "OPAQUE");
                if (am == "MASK") md.alpha_mode = AlphaMode::Mask;
                else if (am == "BLEND") md.alpha_mode = AlphaMode::Blend;
                else md.alpha_mode = AlphaMode::Opaque;

                if (const auto* pbr = obj_get(m, "pbrMetallicRoughness")) {
                    if (const auto* bcf = obj_get(*pbr, "baseColorFactor"); bcf && bcf->is_array()) {
                        const auto& c = *bcf->try_array();
                        if (c.size() >= 4) {
                            md.base_color = Color { data_f32(&c[0], 1.0f), data_f32(&c[1], 1.0f), data_f32(&c[2], 1.0f), data_f32(&c[3], 1.0f) };
                        }
                    }
                    md.metallic  = data_f32(obj_get(*pbr, "metallicFactor"), 1.0f);
                    md.roughness = data_f32(obj_get(*pbr, "roughnessFactor"), 1.0f);
                }
                if (const auto* ef = obj_get(m, "emissiveFactor"); ef && ef->is_array()) {
                    const auto& c = *ef->try_array();
                    if (c.size() >= 3) {
                        md.emissive = Color { data_f32(&c[0], 0.0f), data_f32(&c[1], 0.0f), data_f32(&c[2], 0.0f), 1.0f };
                    }
                }

                const bool mat_existed = conflict == NameConflictPolicy::ReuseExisting &&
                                         !md.name.empty() && ctx.find_material(md.name) != kInvalidMaterialId;
                const MaterialId mid = ctx.register_material(md, rep, conflict);
                if (mid == kInvalidMaterialId) {
                    return false;
                }
                if (!mat_existed) rollback.materials.push_back(mid);
                out_state.materials.push_back(mid);
            }
        }

        // 5. Meshes（合并 primitives 为 MeshData + SubMesh 并自动注册至 Context）
        if (const auto* meshes = obj_get(root, "meshes"); meshes && meshes->is_array()) {
            const auto& arr = *meshes->try_array();
            out_state.meshes.reserve(arr.size());
            for (usize mi = 0; mi < arr.size(); ++mi) {
                const auto& mj = arr[mi];
                MeshData mesh_data {};
                mesh_data.name = std::string(data_str(obj_get(mj, "name")));

                if (const auto* prims = obj_get(mj, "primitives"); prims && prims->is_array()) {
                    const auto& prim_arr = *prims->try_array();
                    for (usize pi = 0; pi < prim_arr.size(); ++pi) {
                        const auto& prim = prim_arr[pi];
                        const auto* attrs = obj_get(prim, "attributes");
                        if (!attrs || !attrs->is_object()) {
                            rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] missing attributes", mi, pi);
                            return false;
                        }

                        auto resolve_attr = [&](
                            std::string_view attr_name,
                            bool required,
                            GltfAccessorType expected_type,
                            u32 expected_comp,
                            i64 expected_count,
                            i32& out_idx
                        ) -> bool {
                            out_idx = -1;
                            const auto* field = obj_get(*attrs, attr_name);
                            if (!field) {
                                if (required) {
                                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] missing required attribute '{}'", mi, pi, attr_name);
                                    return false;
                                }
                                return true;
                            }
                            const i64 raw = data_i64(field, -1);
                            if (raw < 0 || static_cast<usize>(raw) >= accessors.size()) {
                                rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] attribute '{}' references invalid accessor {}", mi, pi, attr_name, raw);
                                return false;
                            }
                            const auto& acc = accessors[static_cast<usize>(raw)];
                            if (acc.buffer_view < 0) {
                                rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] attribute '{}' accessor {} has no bufferView", mi, pi, attr_name, raw);
                                return false;
                            }
                            if (acc.type != expected_type) {
                                rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] attribute '{}' has unexpected accessor type", mi, pi, attr_name);
                                return false;
                            }
                            if (acc.component_type != expected_comp) {
                                rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] attribute '{}' has unsupported componentType {}", mi, pi, attr_name, acc.component_type);
                                return false;
                            }
                            if (expected_count >= 0 && static_cast<i64>(acc.count) != expected_count) {
                                rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] attribute '{}' count ({}) does not match POSITION count ({})", mi, pi, attr_name, acc.count, expected_count);
                                return false;
                            }
                            out_idx = static_cast<i32>(raw);
                            return true;
                        };

                        i32 pos_acc_i  = -1;
                        i32 norm_acc_i = -1;
                        i32 uv_acc_i   = -1;
                        i32 tan_acc_i  = -1;
                        if (!resolve_attr("POSITION", true, GltfAccessorType::Vec3, 5126, -1, pos_acc_i)) {
                            return false;
                        }
                        const auto& pos_acc = accessors[static_cast<usize>(pos_acc_i)];
                        if (!resolve_attr("NORMAL",     false, GltfAccessorType::Vec3, 5126, static_cast<i64>(pos_acc.count), norm_acc_i) ||
                            !resolve_attr("TEXCOORD_0", false, GltfAccessorType::Vec2, 5126, static_cast<i64>(pos_acc.count), uv_acc_i) ||
                            !resolve_attr("TANGENT",    false, GltfAccessorType::Vec4, 5126, static_cast<i64>(pos_acc.count), tan_acc_i)) {
                            return false;
                        }

                        if (mesh_data.vertices.size() > std::numeric_limits<u32>::max() ||
                            pos_acc.count > std::numeric_limits<u32>::max() - static_cast<u32>(mesh_data.vertices.size())) {
                            rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] vertex count overflow", mi);
                            return false;
                        }
                        const u32 base_vertex = static_cast<u32>(mesh_data.vertices.size());
                        mesh_data.vertices.resize(static_cast<usize>(base_vertex) + pos_acc.count);

                        for (u32 vi = 0; vi < pos_acc.count; ++vi) {
                            MeshVertex& vtx = mesh_data.vertices[base_vertex + vi];
                            u32 stride = 0;
                            const u8* p = accessor_elem_ptr(pos_acc, views, buffers, vi, stride);
                            if (!p) {
                                rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] POSITION out of bounds at vertex {}", mi, pi, vi);
                                return false;
                            }
                            f32 tmp3[3] {};
                            read_floats(p, pos_acc.component_type, 3, tmp3);
                            vtx.position = { tmp3[0], tmp3[1], tmp3[2] };

                            if (norm_acc_i >= 0) {
                                const auto& na = accessors[static_cast<usize>(norm_acc_i)];
                                const u8* np = accessor_elem_ptr(na, views, buffers, vi, stride);
                                if (!np) {
                                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] NORMAL out of bounds at vertex {}", mi, pi, vi);
                                    return false;
                                }
                                read_floats(np, na.component_type, 3, tmp3);
                                vtx.normal = { tmp3[0], tmp3[1], tmp3[2] };
                            }
                            if (uv_acc_i >= 0) {
                                const auto& ua = accessors[static_cast<usize>(uv_acc_i)];
                                const u8* up = accessor_elem_ptr(ua, views, buffers, vi, stride);
                                if (!up) {
                                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] TEXCOORD_0 out of bounds at vertex {}", mi, pi, vi);
                                    return false;
                                }
                                f32 tmp2[2] {};
                                read_floats(up, ua.component_type, 2, tmp2);
                                vtx.uv = { tmp2[0], tmp2[1] };
                            }
                            if (tan_acc_i >= 0) {
                                const auto& ta = accessors[static_cast<usize>(tan_acc_i)];
                                const u8* tp = accessor_elem_ptr(ta, views, buffers, vi, stride);
                                if (!tp) {
                                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] TANGENT out of bounds at vertex {}", mi, pi, vi);
                                    return false;
                                }
                                f32 tmp4[4] {};
                                read_floats(tp, ta.component_type, 4, tmp4);
                                vtx.tangent = { tmp4[0], tmp4[1], tmp4[2], tmp4[3] };
                            }
                        }

                        if (mesh_data.indices.size() > std::numeric_limits<u32>::max()) {
                            rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] index count overflow", mi);
                            return false;
                        }
                        const u32 index_offset = static_cast<u32>(mesh_data.indices.size());
                        if (const auto* idx_field = obj_get(prim, "indices")) {
                            const i64 idx_acc_i = data_i64(idx_field, -1);
                            if (idx_acc_i < 0 || static_cast<usize>(idx_acc_i) >= accessors.size()) {
                                rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] references invalid indices accessor {}", mi, pi, idx_acc_i);
                                return false;
                            }
                            const auto& ia = accessors[static_cast<usize>(idx_acc_i)];
                            if (ia.buffer_view < 0 || ia.type != GltfAccessorType::Scalar ||
                                (ia.component_type != 5121 && ia.component_type != 5123 && ia.component_type != 5125)) {
                                rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] indices accessor {} must be SCALAR UNSIGNED_BYTE/SHORT/INT with valid bufferView", mi, pi, idx_acc_i);
                                return false;
                            }
                            if (ia.count > std::numeric_limits<u32>::max() - index_offset) {
                                rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] index count overflow", mi);
                                return false;
                            }
                            mesh_data.indices.reserve(mesh_data.indices.size() + ia.count);
                            for (u32 ii = 0; ii < ia.count; ++ii) {
                                u32 stride = 0;
                                const u8* p = accessor_elem_ptr(ia, views, buffers, ii, stride);
                                if (!p) {
                                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] index out of bounds at {}", mi, pi, ii);
                                    return false;
                                }
                                const u32 elem_idx = read_index_element(p, ia.component_type);
                                if (elem_idx >= pos_acc.count) {
                                    rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] index {} ({}) exceeds vertex count ({})", mi, pi, ii, elem_idx, pos_acc.count);
                                    return false;
                                }
                                mesh_data.indices.push_back(base_vertex + elem_idx);
                            }
                        } else {
                            if (pos_acc.count > std::numeric_limits<u32>::max() - index_offset) {
                                rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] index count overflow", mi);
                                return false;
                            }
                            mesh_data.indices.reserve(mesh_data.indices.size() + pos_acc.count);
                            for (u32 ii = 0; ii < pos_acc.count; ++ii) {
                                mesh_data.indices.push_back(base_vertex + ii);
                            }
                        }

                        const u32 index_count = static_cast<u32>(mesh_data.indices.size()) - index_offset;
                        MaterialId mat_id = kInvalidMaterialId;
                        if (const auto* mat_field = obj_get(prim, "material")) {
                            const i64 mat_idx = data_i64(mat_field, -1);
                            if (mat_idx < 0 || static_cast<usize>(mat_idx) >= out_state.materials.size()) {
                                rep.report(ErrorAge::InvalidArgument, "glTF 2.0 mesh[{}] primitive[{}] references invalid material {}", mi, pi, mat_idx);
                                return false;
                            }
                            mat_id = out_state.materials[static_cast<usize>(mat_idx)];
                        }
                        mesh_data.submeshes.push_back(SubMesh {
                            .index_offset = index_offset,
                            .index_count  = index_count,
                            .material     = mat_id
                        });
                    }
                }

                mesh_data.recompute_bounds();
                const bool mesh_existed = conflict == NameConflictPolicy::ReuseExisting &&
                                          !mesh_data.name.empty() && ctx.find_mesh(mesh_data.name) != kInvalidMeshId;
                const MeshId mid = ctx.register_mesh(mesh_data, rep, conflict);
                if (mid == kInvalidMeshId) {
                    return false;
                }
                if (!mesh_existed) rollback.meshes.push_back(mid);
                out_state.meshes.push_back(mid);
            }
        }

        // 6. Nodes（解析局部 TRS / matrix 与父子关系）
        if (const auto* nodes = obj_get(root, "nodes"); nodes && nodes->is_array()) {
            const auto& arr = *nodes->try_array();
            out_state.nodes.resize(arr.size());
            for (usize i = 0; i < arr.size(); ++i) {
                const auto& nj = arr[i];
                auto& node = out_state.nodes[i];
                node.name = std::string(data_str(obj_get(nj, "name")));
                if (node.name.empty()) {
                    node.name = "node_" + std::to_string(i);
                }

                if (const auto* m_arr = obj_get(nj, "matrix"); m_arr && m_arr->is_array() && m_arr->try_array()->size() == 16) {
                    const auto& ma = *m_arr->try_array();
                    mat4 mat(1.0f);
                    for (usize c = 0; c < 4; ++c) {
                        for (usize r = 0; r < 4; ++r) {
                            mat[c][r] = data_f32(&ma[c * 4 + r], (c == r) ? 1.0f : 0.0f);
                        }
                    }
                    decompose_trs(mat, node.translation, node.rotation, node.scale);
                } else {
                    if (const auto* t = obj_get(nj, "translation"); t && t->is_array() && t->try_array()->size() >= 3) {
                        const auto& ta = *t->try_array();
                        node.translation = { data_f32(&ta[0]), data_f32(&ta[1]), data_f32(&ta[2]) };
                    }
                    if (const auto* r = obj_get(nj, "rotation"); r && r->is_array() && r->try_array()->size() >= 4) {
                        const auto& ra = *r->try_array();
                        // glTF rotation 顺序为 [x, y, z, w]，GLM quat(w, x, y, z)
                        node.rotation = glm::normalize(quat(data_f32(&ra[3], 1.0f), data_f32(&ra[0]), data_f32(&ra[1]), data_f32(&ra[2])));
                    }
                    if (const auto* s = obj_get(nj, "scale"); s && s->is_array() && s->try_array()->size() >= 3) {
                        const auto& sa = *s->try_array();
                        node.scale = { data_f32(&sa[0], 1.0f), data_f32(&sa[1], 1.0f), data_f32(&sa[2], 1.0f) };
                    }
                }

                const i32 mesh_idx = static_cast<i32>(data_i64(obj_get(nj, "mesh"), -1));
                if (mesh_idx >= 0 && static_cast<usize>(mesh_idx) < out_state.meshes.size()) {
                    node.mesh_index = static_cast<u32>(mesh_idx);
                }

                if (const auto* kids = obj_get(nj, "children"); kids && kids->is_array()) {
                    for (const auto& k : *kids->try_array()) {
                        const i64 kid_idx = data_i64(&k, -1);
                        if (kid_idx >= 0 && static_cast<usize>(kid_idx) < arr.size()) {
                            node.children.push_back(static_cast<u32>(kid_idx));
                        }
                    }
                }
            }

            // 建立 parent 索引（若存在 children 边）
            for (usize i = 0; i < out_state.nodes.size(); ++i) {
                for (u32 child_idx : out_state.nodes[i].children) {
                    if (child_idx < out_state.nodes.size() && child_idx != i) {
                        out_state.nodes[child_idx].parent = static_cast<i32>(i);
                    }
                }
            }
        } else if (!out_state.meshes.empty()) {
            // 若 glTF 未写 nodes，自动为每个 mesh 生成根节点
            for (u32 i = 0; i < static_cast<u32>(out_state.meshes.size()); ++i) {
                ModelNode node {};
                node.name = "mesh_" + std::to_string(i);
                node.mesh_index = i;
                out_state.nodes.push_back(std::move(node));
            }
        }

        rollback.committed = true;
        return true;
    }

} // namespace internal

} // namespace age0
