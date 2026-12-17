#pragma once

#include <age0/context.h>
#include <alib0/lua.h>
#include <charconv>

namespace age0 {

    namespace internal {
        struct LuaResourceAccess {
            static std::weak_ptr<ContextState> weak(const Context& ctx) { return ctx.m_state; }
            static Context lock(const std::weak_ptr<ContextState>& state) {
                Context ctx;
                ctx.m_state = state.lock();
                return ctx;
            }
        };
    }

    /// 可选只读 Lua 适配器。类型前缀 + 十进制字符串避免 LuaJIT double 丢失 ID 精度。
    inline void bind_lua_resources(alib0::lua::StateView lua, const Context& context) {
        auto state = internal::LuaResourceAccess::weak(context);
        lua.set_function("age0_find_resource", [state](std::string kind, std::string name) -> std::optional<std::string> {
            auto ctx = internal::LuaResourceAccess::lock(state);
            u64 id {};
            if (kind == "mesh") id = static_cast<u64>(ctx.find_mesh(name));
            else if (kind == "material") id = static_cast<u64>(ctx.find_material(name));
            else if (kind == "texture") id = static_cast<u64>(ctx.find_texture(name));
            if (!id) return std::nullopt;
            return kind + ":" + std::to_string(id);
        });
        lua.set_function("age0_resource_valid", [state](std::string token) {
            const auto sep = token.find(':');
            if (sep == std::string::npos) return false;
            u64 id {};
            const auto end = token.data() + token.size();
            const auto result = std::from_chars(token.data() + sep + 1, end, id);
            if (result.ec != std::errc{} || result.ptr != end || !id) return false;
            auto ctx = internal::LuaResourceAccess::lock(state);
            const auto kind = std::string_view(token).substr(0, sep);
            if (kind == "mesh") return ctx.mesh_info(MeshId{id}).valid;
            if (kind == "texture") return ctx.texture_info(TextureId{id}).valid;
            return kind == "material" && bool(ctx.material_snapshot(MaterialId{id}));
        });
    }

}
