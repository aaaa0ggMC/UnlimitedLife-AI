#include "internal/state.h"

#include <alib0/data/json.h>
#include <ave0/shape.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <numbers>

namespace age0 {

namespace {

    // C++26 #embed 内嵌默认 3D 物体着色器（使用 128B RenderConstants）、Clustered Forward+ 计算着色器与深度阴影着色器
    alignas(4) constexpr unsigned char kDefaultObjVertSpv[] = {
        #embed "../../assets/age0/shaders/default-object-vert.spv"
    };
    alignas(4) constexpr unsigned char kDefaultObjFragSpv[] = {
        #embed "../../assets/age0/shaders/default-object-frag.spv"
    };
    alignas(4) constexpr unsigned char kClusterCullCompSpv[] = {
        #embed "../../assets/age0/shaders/cluster-cull-comp.spv"
    };
    alignas(4) constexpr unsigned char kShadowDepthVertSpv[] = {
        #embed "../../assets/age0/shaders/shadow-depth-vert.spv"
    };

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

    RenderQueue queue_from_alpha_mode(AlphaMode mode) noexcept {
        switch (mode) {
        case AlphaMode::Opaque: return RenderQueue::Opaque;
        case AlphaMode::Mask:   return RenderQueue::AlphaTest;
        case AlphaMode::Blend:  return RenderQueue::Transparent;
        }
        return RenderQueue::Opaque;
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

    bool parse_gltf_json_and_buffers(
        Context& ctx,
        std::string_view json_text,
        std::span<const u8> glb_bin_chunk,
        std::string_view base_dir,
        std::string_view model_name,
        internal::ModelState& out_state,
        NameConflictPolicy conflict,
        Reporter rep
    ) {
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
                    std::filesystem::path full_path = base_dir.empty()
                        ? std::filesystem::path(uri)
                        : (std::filesystem::path(base_dir) / std::filesystem::path(uri));
                    auto io = alib0::load_entry(full_path.string(), rep).open();
                    auto raw = io.read_all_bytes(rep);
                    if (!raw.has_value()) {
                        rep.report(ErrorAge::InvalidArgument, "glTF 2.0 failed to load external buffer '{}'", full_path.string());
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

                const MaterialId mid = ctx.register_material(md, rep, conflict);
                if (mid == kInvalidMaterialId) {
                    return false;
                }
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
                const MeshId mid = ctx.register_mesh(mesh_data, rep, conflict);
                if (mid == kInvalidMeshId) {
                    return false;
                }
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

        return true;
    }

} // namespace

// ==================== MeshData 过程式几何 ====================

void MeshData::recompute_bounds() noexcept {
    if (vertices.empty()) {
        aabb_min = vec3(0.0f);
        aabb_max = vec3(0.0f);
        return;
    }
    vec3 mn(std::numeric_limits<f32>::max());
    vec3 mx(std::numeric_limits<f32>::lowest());
    for (const auto& v : vertices) {
        mn = glm::min(mn, v.position);
        mx = glm::max(mx, v.position);
    }
    aabb_min = mn;
    aabb_max = mx;
}

MeshData MeshData::cube(f32 size, std::string_view mesh_name) {
    const f32 h = size * 0.5f;
    MeshData m {};
    m.name.assign(mesh_name.data(), mesh_name.size());

    struct Face { vec3 n; vec3 u; vec3 v; };
    constexpr Face kFaces[6] = {
        { {  0,  0,  1 }, {  1,  0,  0 }, { 0,  1,  0 } }, // +Z
        { {  0,  0, -1 }, { -1,  0,  0 }, { 0,  1,  0 } }, // -Z
        { {  1,  0,  0 }, {  0,  0, -1 }, { 0,  1,  0 } }, // +X
        { { -1,  0,  0 }, {  0,  0,  1 }, { 0,  1,  0 } }, // -X
        { {  0,  1,  0 }, {  1,  0,  0 }, { 0,  0, -1 } }, // +Y
        { {  0, -1,  0 }, {  1,  0,  0 }, { 0,  0,  1 } }  // -Y
    };

    m.vertices.reserve(24);
    m.indices.reserve(36);
    for (u32 f = 0; f < 6; ++f) {
        const auto& fc = kFaces[f];
        const u32 base = f * 4;
        const vec3 c = fc.n * h;
        const vec4 tan(fc.u.x, fc.u.y, fc.u.z, 1.0f);
        m.vertices.push_back({ c - fc.u * h - fc.v * h, fc.n, { 0.0f, 1.0f }, tan });
        m.vertices.push_back({ c + fc.u * h - fc.v * h, fc.n, { 1.0f, 1.0f }, tan });
        m.vertices.push_back({ c + fc.u * h + fc.v * h, fc.n, { 1.0f, 0.0f }, tan });
        m.vertices.push_back({ c - fc.u * h + fc.v * h, fc.n, { 0.0f, 0.0f }, tan });
        m.indices.insert(m.indices.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
    }
    m.submeshes.push_back(SubMesh { 0, 36, kInvalidMaterialId });
    m.recompute_bounds();
    return m;
}

MeshData MeshData::plane(f32 width, f32 depth, std::string_view mesh_name) {
    const f32 hw = width * 0.5f;
    const f32 hd = depth * 0.5f;
    MeshData m {};
    m.name.assign(mesh_name.data(), mesh_name.size());
    m.vertices = {
        { { -hw, 0.0f,  hd }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f, 1.0f } },
        { {  hw, 0.0f,  hd }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 1.0f }, { 1.0f, 0.0f, 0.0f, 1.0f } },
        { {  hw, 0.0f, -hd }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f } },
        { { -hw, 0.0f, -hd }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f, 1.0f } }
    };
    m.indices = { 0, 1, 2, 0, 2, 3 };
    m.submeshes.push_back(SubMesh { 0, 6, kInvalidMaterialId });
    m.recompute_bounds();
    return m;
}

MeshData MeshData::sphere(f32 radius, u32 rings, u32 sectors, std::string_view mesh_name) {
    rings   = std::max(rings, 4u);
    sectors = std::max(sectors, 6u);
    MeshData m {};
    m.name.assign(mesh_name.data(), mesh_name.size());

    constexpr f32 kPi = std::numbers::pi_v<f32>;
    for (u32 r = 0; r <= rings; ++r) {
        const f32 v = static_cast<f32>(r) / static_cast<f32>(rings);
        const f32 phi = v * kPi;
        for (u32 s = 0; s <= sectors; ++s) {
            const f32 u = static_cast<f32>(s) / static_cast<f32>(sectors);
            const f32 theta = u * 2.0f * kPi;
            const vec3 n {
                std::sin(phi) * std::cos(theta),
                std::cos(phi),
                std::sin(phi) * std::sin(theta)
            };
            const vec3 t { -std::sin(theta), 0.0f, std::cos(theta) };
            m.vertices.push_back(MeshVertex {
                .position = n * radius,
                .normal   = n,
                .uv       = { u, v },
                .tangent  = { t.x, t.y, t.z, 1.0f }
            });
        }
    }
    const u32 stride = sectors + 1;
    for (u32 r = 0; r < rings; ++r) {
        for (u32 s = 0; s < sectors; ++s) {
            const u32 a = r * stride + s;
            const u32 b = a + stride;
            // 右手系 CCW 绕序，使 cross(e1, e2) 与外向法线 n 同向（与 cube / plane 约定一致）
            m.indices.insert(m.indices.end(), { a, a + 1, b, a + 1, b + 1, b });
        }
    }
    m.submeshes.push_back(SubMesh { 0, static_cast<u32>(m.indices.size()), kInvalidMaterialId });
    m.recompute_bounds();
    return m;
}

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

namespace internal {

std::array<ave0::DescriptorBinding, 7> make_cluster_light_bindings() noexcept {
    constexpr VkShaderStageFlags cs_fs = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    constexpr VkShaderStageFlags fs    = VK_SHADER_STAGE_FRAGMENT_BIT;
    return {
        ave0::DescriptorBinding { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1, cs_fs, nullptr, 0 },
        ave0::DescriptorBinding { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, cs_fs, nullptr, 0 },
        ave0::DescriptorBinding { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, cs_fs, nullptr, 0 },
        ave0::DescriptorBinding { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, cs_fs, nullptr, 0 },
        ave0::DescriptorBinding { 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, fs,    nullptr, 0 },
        ave0::DescriptorBinding { 5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1, fs,    nullptr, 0 },
        ave0::DescriptorBinding { 6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, fs,    nullptr, 0 }
    };
}

bool ContextState::ensure_light_ubo_layout(Reporter rep) {
    if (light_ubo_layout.valid()) {
        return true;
    }
    if (!ensure_device(nullptr, rep)) {
        return false;
    }
    const auto bindings = make_cluster_light_bindings();
    ave0::DescriptorSetLayoutInfo dinfo {};
    dinfo.bindings.assign(bindings.begin(), bindings.end());
    return light_ubo_layout.create(device, dinfo, rep);
}

bool ContextState::ensure_shadow_resources(Reporter rep) {
    if (shadow_sampler.valid() && fallback_shadow_image.valid()) {
        return true;
    }
    if (!ensure_device(nullptr, rep)) {
        return false;
    }

    if (!shadow_sampler.valid()) {
        ave0::SamplerCreateInfo sci {};
        sci.mag_filter     = ave0::Filter::Linear;
        sci.min_filter     = ave0::Filter::Linear;
        sci.mipmap_mode    = ave0::SamplerMipmapMode::Nearest;
        sci.address_u      = ave0::AddressMode::ClampToBorder;
        sci.address_v      = ave0::AddressMode::ClampToBorder;
        sci.address_w      = ave0::AddressMode::ClampToBorder;
        sci.compare_enable = true;
        sci.compare_op     = ave0::CompareOp::LessOrEqual;
        sci.border_color   = ave0::BorderColor::FloatOpaqueWhite;
        if (!shadow_sampler.create(device, sci, rep)) {
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create shadow PCF sampler");
            return false;
        }
    }

    if (!fallback_shadow_image.valid()) {
        ave0::ImageCreateInfo ici {};
        ici.width  = 1;
        ici.height = 1;
        ici.format = ave0::Format::D32Sfloat;
        ici.usage  = ave0::ImageUsage::DepthStencilAttachment | ave0::ImageUsage::Sampled | ave0::ImageUsage::TransferDst;
        ici.aspect = ave0::ImageAspect::Depth;
        if (!fallback_shadow_image.create(device, ici, rep)) {
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create 1x1 fallback shadow depth image");
            return false;
        }

        // 将 1x1 占位深度图清为 1.0 并转换至 SHADER_READ_ONLY_OPTIMAL（保证零 Validation 报错）
        bool submitted = false;
        {
            std::lock_guard lock(queue_mutex);
            submitted = upload_ctx.submit_immediate([&](VkCommandBuffer cmd) {
                const VkImageSubresourceRange range { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
                ave0::UploadContext::cmd_image_barrier(
                    cmd, fallback_shadow_image.handle(),
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                    range
                );
                const VkClearDepthStencilValue clear_val { 1.0f, 0 };
                vkCmdClearDepthStencilImage(cmd, fallback_shadow_image.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear_val, 1, &range);
                ave0::UploadContext::cmd_image_barrier(
                    cmd, fallback_shadow_image.handle(),
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                    range
                );
            }, rep);
        }
        if (!submitted) {
            fallback_shadow_image.destroy();
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to initialize 1x1 fallback shadow depth image");
            return false;
        }
        fallback_shadow_image.set_layout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    return true;
}

bool ContextState::ensure_shadow_depth_pass(VkRenderPass legacy_rp, Reporter rep) {
    if (shadow_depth_pass.valid()) {
        return true;
    }
    if (!ensure_device(nullptr, rep)) {
        return false;
    }

    // 复用 MeshVertex（48B 步长），仅保留 location 0 (vec3 position)
    auto vi = ave0::vertex_layout<MeshVertex>().build(rep);
    if (vi.attributes.size() > 1) {
        vi.attributes.resize(1);
    }

    ave0::GraphicsPassDesc desc {};
    desc.vertex_input        = vi;
    desc.push_constants      = {
        VkPushConstantRange {
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
            .offset     = 0,
            .size       = static_cast<u32>(sizeof(mat4))
        }
    };
    desc.cull_mode           = VK_CULL_MODE_NONE;
    desc.depth_test          = true;
    desc.depth_write         = true;
    desc.depth_compare       = VK_COMPARE_OP_LESS_OR_EQUAL;
    desc.depth_bias_enable   = true;
    desc.depth_bias_constant = 1.25f;
    desc.depth_bias_slope    = 1.75f;
    desc.depth_only          = true;
    desc.blend_enable        = false;
    if (device.using_dynamic_rendering()) {
        desc.depth_format = VK_FORMAT_D32_SFLOAT;
    } else {
        desc.render_pass  = legacy_rp;
    }

    auto vert_io = alib0::load_entry_from_memory_view(
        std::as_bytes(std::span(kShadowDepthVertSpv)),
        "age0:shadow_depth.vert.spv"
    ).open();
    alib0::IOContext empty_frag {};
    if (!shadow_depth_pass.create(device, vert_io, empty_frag, desc, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create Shadow Atlas depth-only pipeline");
        return false;
    }
    return true;
}

bool ContextState::ensure_cluster_cull_pass(Reporter rep) {
    if (cluster_cull_pass.valid()) {
        return true;
    }
    if (!ensure_light_ubo_layout(rep)) {
        return false;
    }
    const auto& pd_info = physical_device.info();
    const auto graphics_family = pd_info.indices.graphics;
    const bool graphics_supports_compute = graphics_family.has_value() &&
        (*graphics_family < pd_info.queue_families.size()) &&
        ((pd_info.queue_families[*graphics_family].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0);
    if (!graphics_supports_compute) {
        rep.report(
            ErrorAge::NotSupported,
            "AGE0 graphics queue family does not support VK_QUEUE_COMPUTE_BIT; cluster culling compute pass unavailable"
        );
        return false;
    }
    const auto bindings = make_cluster_light_bindings();
    auto comp_io = alib0::load_entry_from_memory_view(
        std::as_bytes(std::span(kClusterCullCompSpv)),
        "age0:cluster_cull.comp.spv"
    ).open();
    if (!cluster_cull_pass.create(device, comp_io, bindings, {}, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create Clustered Forward+ compute pass");
        return false;
    }
    return true;
}

bool ContextState::ensure_fallback_light_ubo(Reporter rep) {
    if (fallback_light_set != VK_NULL_HANDLE && fallback_light_ubo.valid()) {
        return true;
    }
    if (!ensure_light_ubo_layout(rep) || !ensure_shadow_resources(rep)) {
        return false;
    }

    if (!fallback_light_ubo.create(device, ave0::BufferCreateInfo {
            .size           = sizeof(SceneLightHeaderUbo),
            .usage          = ave0::BufferUsage::Uniform,
            .memory_usage   = ave0::MemoryUsage::CpuToGpu,
            .persistent_map = true
        }, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create fallback SceneLightHeaderUbo");
        return false;
    }
    if (void* ptr = fallback_light_ubo.map(rep); ptr != nullptr) {
        SceneLightHeaderUbo defaults {};
        defaults.camera_pos_count.w = 0.0f;
        defaults.dir_color_pad.w    = -1.0f;
        std::memcpy(ptr, &defaults, sizeof(defaults));
        if (!fallback_light_ubo.flush(0, sizeof(defaults), rep)) {
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to flush fallback SceneLightHeaderUbo");
            return false;
        }
    }

    if (!fallback_lights_ssbo.create(device, ave0::BufferCreateInfo {
            .size         = sizeof(GpuLocalLight),
            .usage        = ave0::BufferUsage::Storage,
            .memory_usage = ave0::MemoryUsage::GpuOnly
        }, rep) ||
        !fallback_counts_ssbo.create(device, ave0::BufferCreateInfo {
            .size         = sizeof(u32),
            .usage        = ave0::BufferUsage::Storage,
            .memory_usage = ave0::MemoryUsage::GpuOnly
        }, rep) ||
        !fallback_indices_ssbo.create(device, ave0::BufferCreateInfo {
            .size         = sizeof(u32),
            .usage        = ave0::BufferUsage::Storage,
            .memory_usage = ave0::MemoryUsage::GpuOnly
        }, rep) ||
        !fallback_materials_ssbo.create(device, ave0::BufferCreateInfo {
            .size           = sizeof(GpuMaterialData),
            .usage          = ave0::BufferUsage::Storage,
            .memory_usage   = ave0::MemoryUsage::CpuToGpu,
            .persistent_map = true
        }, rep) ||
        !fallback_shadow_tiles_ssbo.create(device, ave0::BufferCreateInfo {
            .size           = sizeof(GpuShadowTile) * age0_shadow_atlas_max_tiles,
            .usage          = ave0::BufferUsage::Storage,
            .memory_usage   = ave0::MemoryUsage::CpuToGpu,
            .persistent_map = true
        }, rep)) {
        rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to create fallback cluster/material/shadow SSBOs");
        return false;
    }
    if (void* ptr = fallback_materials_ssbo.map(rep); ptr != nullptr) {
        const GpuMaterialData def_mat {};
        std::memcpy(ptr, &def_mat, sizeof(def_mat));
        if (!fallback_materials_ssbo.flush(0, sizeof(def_mat), rep)) {
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to flush fallback materials SSBO");
            return false;
        }
    }
    if (void* ptr = fallback_shadow_tiles_ssbo.map(rep); ptr != nullptr) {
        std::array<GpuShadowTile, age0_shadow_atlas_max_tiles> empty_tiles {};
        std::memcpy(ptr, empty_tiles.data(), sizeof(empty_tiles));
        if (!fallback_shadow_tiles_ssbo.flush(0, sizeof(empty_tiles), rep)) {
            rep.report(ErrorAge::BackendInitFailed, "AGE0 failed to flush fallback shadow tiles SSBO");
            return false;
        }
    }

    ave0::DescriptorPoolCreateInfo dpci {};
    dpci.max_sets   = 1;
    dpci.pool_sizes = {
        VkDescriptorPoolSize { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1 },
        VkDescriptorPoolSize { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         5 },
        VkDescriptorPoolSize { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 }
    };
    dpci.flags      = 0;
    if (!fallback_light_pool.create(device, dpci, rep)) {
        return false;
    }
    const auto allocated = fallback_light_pool.allocate(light_ubo_layout.handle(), rep);
    fallback_light_set = allocated.handle();
    if (fallback_light_set == VK_NULL_HANDLE) {
        return false;
    }

    const VkDescriptorBufferInfo bi0 { fallback_light_ubo.handle(),         0, sizeof(SceneLightHeaderUbo) };
    const VkDescriptorBufferInfo bi1 { fallback_lights_ssbo.handle(),       0, sizeof(GpuLocalLight) };
    const VkDescriptorBufferInfo bi2 { fallback_counts_ssbo.handle(),       0, sizeof(u32) };
    const VkDescriptorBufferInfo bi3 { fallback_indices_ssbo.handle(),      0, sizeof(u32) };
    const VkDescriptorBufferInfo bi4 { fallback_materials_ssbo.handle(),    0, sizeof(GpuMaterialData) };
    const VkDescriptorBufferInfo bi5 { fallback_shadow_tiles_ssbo.handle(), 0, sizeof(GpuShadowTile) * age0_shadow_atlas_max_tiles };
    const VkDescriptorImageInfo  ii6 { shadow_sampler.handle(), fallback_shadow_image.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

    std::array<VkWriteDescriptorSet, 7> writes {};
    for (u32 i = 0; i < 7; ++i) {
        writes[i].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet          = fallback_light_set;
        writes[i].dstBinding      = i;
        writes[i].descriptorCount = 1;
        if (i == 0)      writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        else if (i < 6)  writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        else             writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    }
    writes[0].pBufferInfo = &bi0;
    writes[1].pBufferInfo = &bi1;
    writes[2].pBufferInfo = &bi2;
    writes[3].pBufferInfo = &bi3;
    writes[4].pBufferInfo = &bi4;
    writes[5].pBufferInfo = &bi5;
    writes[6].pImageInfo  = &ii6;
    vkUpdateDescriptorSets(device.handle(), static_cast<u32>(writes.size()), writes.data(), 0, nullptr);
    return true;
}

ObjectPipelineEntry* ContextState::get_or_create_object_pass(
    const ObjectPipelineKey& key,
    bool has_depth,
    Reporter rep
) {
    if (!ensure_device(nullptr, rep)) {
        return nullptr;
    }

    for (auto& entry : object_pipelines) {
        if (entry.key == key && entry.pass.valid()) {
            return &entry;
        }
    }

    // 首次命中该 (ShaderId, ResolvedSpec)：若注册了动态加载钩子，按 Spec 按需解析着色器变体
    ShaderVariantResolver resolver {};
    {
        std::lock_guard lock(resource_mutex);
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
        : std::span<const u8>(kDefaultObjFragSpv);

    auto vert_io = alib0::load_entry_from_memory_view(std::as_bytes(vert_bytes), "age0:object.vert.spv").open();
    auto frag_io = alib0::load_entry_from_memory_view(std::as_bytes(frag_bytes), "age0:object.frag.spv").open();

    ave0::GraphicsPass pass {};
    if (!pass.create(device, vert_io, frag_io, desc, rep)) {
        rep.report(ErrorAge::RenderTargetFailed, "AGE0 failed to build cached 3D object pipeline (shader_id={})", key.shader_id);
        return nullptr;
    }

    object_pipelines.push_back(ObjectPipelineEntry {
        .key            = key,
        .pass           = std::move(pass),
        .uses_light_ubo = uses_light_ubo
    });
    return &object_pipelines.back();
}

} // namespace internal

// ==================== Model ====================

Model::~Model() {
    destroy();
}

Model::Model(Model&& other) noexcept = default;
Model& Model::operator=(Model&& other) noexcept = default;

bool Model::create_from_mesh(Context& ctx, const MeshData& mesh, const MaterialData& material, Reporter rep) {
    if (!ctx.valid()) {
        rep.report(ErrorAge::NotInitialized, "Model::create_from_mesh requires a valid age0::Context");
        return false;
    }

    destroy();
    auto st = std::make_shared<internal::ModelState>();
    st->ctx  = internal::StateAccess::get(ctx);
    st->name = mesh.name.empty() ? "Model" : mesh.name;

    const MaterialId mat_id = ctx.register_material(material, rep);
    if (mat_id == kInvalidMaterialId) return false;
    st->materials.push_back(mat_id);

    MeshData copy = mesh;
    if (copy.submeshes.empty() && !copy.indices.empty()) {
        copy.submeshes.push_back(SubMesh { 0, static_cast<u32>(copy.indices.size()), mat_id });
    } else {
        for (auto& sm : copy.submeshes) {
            if (sm.material == kInvalidMaterialId) sm.material = mat_id;
        }
    }

    const MeshId mesh_id = ctx.register_mesh(copy, rep);
    if (mesh_id == kInvalidMeshId) return false;
    st->meshes.push_back(mesh_id);

    ModelNode root {};
    root.name       = st->name;
    root.parent     = -1;
    root.mesh_index = 0;
    st->nodes.push_back(std::move(root));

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
        rep.report(ErrorAge::InvalidArgument, "Model::load failed to read entry '{}'", entry.path);
        return false;
    }

    const auto* bytes = reinterpret_cast<const u8*>(raw_opt->data());
    const usize byte_len = raw_opt->size();

    destroy();
    auto st = std::make_shared<internal::ModelState>();
    st->ctx = internal::StateAccess::get(ctx);

    const std::string path_str(entry.path.begin(), entry.path.end());
    std::filesystem::path fs_path(path_str);
    st->name = fs_path.stem().empty() ? "Model" : fs_path.stem().string();
    const std::string base_dir = entry.is_memory() ? std::string{} : fs_path.parent_path().string();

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

        if (!parse_gltf_json_and_buffers(ctx, json_chunk, bin_chunk, base_dir, st->name, *st, conflict, rep)) {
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
        if (!parse_gltf_json_and_buffers(ctx, json_sv, {}, base_dir, st->name, *st, conflict, rep)) {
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
    return create_from_mesh(ctx, md, default_mat, rep);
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
            if (const auto it = m_state->ctx->meshes.find(mesh_id); it != m_state->ctx->meshes.end()) {
                if (!it->second.submeshes.empty()) {
                    resolved[i].mat_id = it->second.submeshes[0].material;
                }
            }
            if (resolved[i].mat_id != kInvalidMaterialId) {
                if (const auto mit = m_state->ctx->materials.find(resolved[i].mat_id); mit != m_state->ctx->materials.end()) {
                    resolved[i].has_mat  = true;
                    resolved[i].mat_data = mit->second.data;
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
