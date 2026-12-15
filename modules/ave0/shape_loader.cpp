#include <ave0/shape/loader.h>

#include <array>
#include <bit>
#include <cctype>
#include <charconv>
#include <cstring>
#include <string>
#include <unordered_map>

namespace ave0 {

namespace internal {

    constexpr usize stl_header_bytes   = 84;
    constexpr usize stl_triangle_bytes = 50; // 12B normal + 36B 3xvec3 + 2B attr
    constexpr usize fnv1a_offset_basis = 1469598103934665603ULL;
    constexpr usize fnv1a_prime        = 1099511628211ULL;

    struct FaceRef {
        i32 v  { -1 };
        i32 vt { -1 };
        i32 vn { -1 };

        friend constexpr bool operator==(const FaceRef&, const FaceRef&) = default;
    };

    struct FaceRefHash {
        [[nodiscard]] usize operator()(const FaceRef& r) const noexcept {
            usize h = fnv1a_offset_basis;
            const auto mix = [&h](i32 x) noexcept {
                h ^= static_cast<usize>(static_cast<u32>(x));
                h *= fnv1a_prime;
            };
            mix(r.v);
            mix(r.vt);
            mix(r.vn);
            return h;
        }
    };

    inline void skip_ws(std::string_view& sv) noexcept {
        while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
            sv.remove_prefix(1);
        }
    }

    template<usize N>
    [[nodiscard]] std::array<f32, N> parse_floats(std::string_view text) noexcept {
        std::array<f32, N> out {};
        for (usize i = 0; i < N; ++i) {
            skip_ws(text);
            if (text.empty()) break;
            f32 val = 0.0f;
            const auto res = std::from_chars(text.data(), text.data() + text.size(), val);
            if (res.ec != std::errc{}) break;
            out[i] = val;
            text.remove_prefix(static_cast<usize>(res.ptr - text.data()));
        }
        return out;
    }

    [[nodiscard]] FaceRef parse_face_token(std::string_view token) noexcept {
        auto next_int = [&](std::string_view& s) noexcept -> i32 {
            if (s.empty()) return 0;
            i32 val = 0;
            const auto res = std::from_chars(s.data(), s.data() + s.size(), val);
            if (res.ec != std::errc{}) return 0;
            s.remove_prefix(static_cast<usize>(res.ptr - s.data()));
            return val;
        };

        FaceRef ref;
        ref.v = next_int(token);
        if (!token.empty() && token.front() == '/') {
            token.remove_prefix(1);
            if (!token.empty() && token.front() == '/') {
                token.remove_prefix(1);
                ref.vn = next_int(token);
            } else {
                ref.vt = next_int(token);
                if (!token.empty() && token.front() == '/') {
                    token.remove_prefix(1);
                    ref.vn = next_int(token);
                }
            }
        }

        if (ref.v  == 0) ref.v  = -1;
        if (ref.vt == 0) ref.vt = -1;
        if (ref.vn == 0) ref.vn = -1;
        return ref;
    }

    [[nodiscard]] bool starts_with_solid(std::string_view data) noexcept {
        skip_ws(data);
        return data.starts_with("solid");
    }

    template<class Func>
    void for_each_line(std::string_view data, Func&& func) {
        usize pos = 0;
        while (pos < data.size()) {
            usize end = data.find('\n', pos);
            if (end == std::string_view::npos) end = data.size();
            auto line = data.substr(pos, end - pos);
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            func(line);
            pos = end + 1;
        }
    }

    [[nodiscard]] constexpr i32 fix_obj_index(i32 index, usize count) noexcept {
        if (index > 0) return index - 1;
        if (index < 0) return static_cast<i32>(count) + index;
        return -1;
    }

    template<class T>
    [[nodiscard]] T read_le(const std::byte* p) noexcept {
        static_assert(sizeof(T) == 4);
        u32 bits = 0;
        std::memcpy(&bits, p, sizeof(bits));
        if constexpr (std::endian::native != std::endian::little) {
            bits = std::byteswap(bits);
        }
        return std::bit_cast<T>(bits);
    }

    [[nodiscard]] Shape parse_obj(std::string_view data, const ShapeLoadOptions& options) {
        Shape shape;
        std::vector<vec3> positions;
        std::vector<vec3> normals;
        std::vector<vec2> uvs;
        std::unordered_map<FaceRef, u32, FaceRefHash> cache;
        std::vector<FaceRef> faces;
        i32 max_v  = -1;
        i32 max_vt = -1;
        i32 max_vn = -1;

        const auto emit_vertex = [&](const FaceRef& ref) -> u32 {
            if (const auto it = cache.find(ref); it != cache.end()) {
                return it->second;
            }
            Shape::Vertex v {};
            if (ref.v >= 0)  v.position = positions[static_cast<usize>(ref.v)];
            if (ref.vt >= 0) {
                v.uv = uvs[static_cast<usize>(ref.vt)];
                if (options.flip_v) v.uv.y = 1.0f - v.uv.y;
            }
            if (ref.vn >= 0) v.normal = normals[static_cast<usize>(ref.vn)];

            const auto id = static_cast<u32>(shape.vertices.size());
            shape.vertices.push_back(v);
            cache.emplace(ref, id);
            return id;
        };

        for_each_line(data, [&](std::string_view line) {
            skip_ws(line);
            if (line.empty() || line.front() == '#') return;

            if (line.starts_with("v ")) {
                const auto xyz = parse_floats<3>(line.substr(2));
                positions.emplace_back(xyz[0], xyz[1], xyz[2]);
            } else if (line.starts_with("vn ")) {
                const auto xyz = parse_floats<3>(line.substr(3));
                normals.emplace_back(xyz[0], xyz[1], xyz[2]);
            } else if (line.starts_with("vt ")) {
                const auto xy = parse_floats<2>(line.substr(3));
                uvs.emplace_back(xy[0], xy[1]);
            } else if (line.starts_with("f ")) {
                std::vector<FaceRef> refs;
                std::string_view rest = line.substr(2);
                while (!rest.empty()) {
                    skip_ws(rest);
                    if (rest.empty()) break;
                    usize sp = 0;
                    while (sp < rest.size() && !std::isspace(static_cast<unsigned char>(rest[sp]))) {
                        ++sp;
                    }
                    refs.push_back(parse_face_token(rest.substr(0, sp)));
                    rest.remove_prefix(sp);
                }
                if (refs.size() < 3) return;
                for (auto& ref : refs) {
                    ref.v  = fix_obj_index(ref.v, positions.size());
                    ref.vt = fix_obj_index(ref.vt, uvs.size());
                    ref.vn = fix_obj_index(ref.vn, normals.size());
                    if (ref.v  > max_v)  max_v  = ref.v;
                    if (ref.vt > max_vt) max_vt = ref.vt;
                    if (ref.vn > max_vn) max_vn = ref.vn;
                }
                for (usize i = 2; i < refs.size(); ++i) {
                    faces.push_back(refs[0]);
                    faces.push_back(refs[i - 1]);
                    faces.push_back(refs[i]);
                }
            }
        });

        if (max_v >= 0 && static_cast<usize>(max_v) >= positions.size()) return Shape {};
        if (max_vt >= 0 && static_cast<usize>(max_vt) >= uvs.size()) return Shape {};
        if (max_vn >= 0 && static_cast<usize>(max_vn) >= normals.size()) return Shape {};

        shape.indices.reserve(faces.size());
        for (const auto& ref : faces) {
            shape.indices.push_back(emit_vertex(ref));
        }
        return shape;
    }

    [[nodiscard]] Shape parse_stl_binary(std::string_view data, const ShapeLoadOptions& options) {
        Shape shape;
        if (data.size() < stl_header_bytes) return shape;

        const auto* base = reinterpret_cast<const std::byte*>(data.data());
        u32 count = read_le<u32>(base + 80);
        const usize available = (data.size() - stl_header_bytes) / stl_triangle_bytes;
        if (static_cast<usize>(count) > available) {
            count = static_cast<u32>(available);
        }

        shape.vertices.reserve(static_cast<usize>(count) * 3);
        shape.indices.reserve(static_cast<usize>(count) * 3);

        const std::byte* p = base + stl_header_bytes;
        const vec2 uv(0.0f, options.flip_v ? 1.0f : 0.0f);

        for (u32 i = 0; i < count; ++i) {
            vec3 normal(0.0f);
            for (int c = 0; c < 3; ++c) {
                normal[c] = read_le<f32>(p);
                p += sizeof(f32);
            }
            const auto base_idx = static_cast<u32>(shape.vertices.size());
            for (int j = 0; j < 3; ++j) {
                vec3 pos(0.0f);
                for (int c = 0; c < 3; ++c) {
                    pos[c] = read_le<f32>(p);
                    p += sizeof(f32);
                }
                shape.vertices.push_back(Shape::Vertex {
                    .position = pos,
                    .normal   = normal,
                    .uv       = uv
                });
                shape.indices.push_back(base_idx + static_cast<u32>(j));
            }
            p += 2; // attribute byte count
        }
        return shape;
    }

    [[nodiscard]] Shape parse_stl_ascii(std::string_view data, const ShapeLoadOptions& options) {
        Shape shape;
        vec3 normal(0.0f);
        bool have_normal = false;
        std::array<vec3, 3> tri {};
        int tri_verts = 0;

        const vec2 uv(0.0f, options.flip_v ? 1.0f : 0.0f);
        const auto flush_tri = [&]() {
            if (tri_verts < 3 || !have_normal) return;
            const auto base_idx = static_cast<u32>(shape.vertices.size());
            for (int j = 0; j < 3; ++j) {
                shape.vertices.push_back(Shape::Vertex {
                    .position = tri[static_cast<usize>(j)],
                    .normal   = normal,
                    .uv       = uv
                });
                shape.indices.push_back(base_idx + static_cast<u32>(j));
            }
            tri_verts = 0;
            have_normal = false;
        };

        for_each_line(data, [&](std::string_view line) {
            skip_ws(line);
            if (line.empty()) return;

            if (line.starts_with("facet normal")) {
                const auto xyz = parse_floats<3>(line.substr(12));
                normal = vec3(xyz[0], xyz[1], xyz[2]);
                have_normal = true;
            } else if (line.starts_with("vertex")) {
                const auto xyz = parse_floats<3>(line.substr(6));
                if (tri_verts < 3) {
                    tri[static_cast<usize>(tri_verts)] = vec3(xyz[0], xyz[1], xyz[2]);
                }
                ++tri_verts;
                if (tri_verts == 3) {
                    flush_tri();
                } else if (tri_verts > 3) {
                    tri_verts = 0;
                    have_normal = false;
                }
            } else if (line.starts_with("endsolid")) {
                flush_tri();
            }
        });

        return shape;
    }

} // namespace internal

Shape ShapeLoader::parse(std::string_view data, ShapeFormat format, ShapeLoadOptions options) {
    if (format == ShapeFormat::Auto) {
        format = internal::starts_with_solid(data) ? ShapeFormat::Stl : ShapeFormat::Obj;
    }
    if (format == ShapeFormat::Obj) {
        return internal::parse_obj(data, options);
    }
    if (internal::starts_with_solid(data)) {
        return internal::parse_stl_ascii(data, options);
    }
    return internal::parse_stl_binary(data, options);
}

std::optional<Shape> ShapeLoader::from_memory(
    std::string_view data,
    ShapeFormat format,
    ShapeLoadOptions options,
    Reporter rep
) {
    if (data.empty()) {
        rep.report(ErrorAve::ShapeLoadFailed,
            "ShapeLoader: input data is empty (format={})", to_string(format));
        return std::nullopt;
    }
    return parse(data, format, options);
}

std::optional<Shape> ShapeLoader::from_io(
    alib0::IOContext& io,
    ShapeFormat format,
    ShapeLoadOptions options,
    Reporter rep
) {
    if (!io.is_open()) {
        rep.report(ErrorAve::ShapeLoadFailed,
            "ShapeLoader::from_io: IOContext is not open (format={})", to_string(format));
        return std::nullopt;
    }
    const auto text = io.read_all_text(rep);
    if (!text) return std::nullopt;
    return from_memory(*text, format, options, rep);
}

std::optional<Shape> ShapeLoader::from_entry(
    const alib0::Entry& entry,
    ShapeFormat format,
    ShapeLoadOptions options,
    Reporter rep
) {
    auto io = entry.open(alib0::IOOpenOptions {}, rep);
    if (!io.is_open()) return std::nullopt;
    return from_io(io, format, options, rep);
}

} // namespace ave0
