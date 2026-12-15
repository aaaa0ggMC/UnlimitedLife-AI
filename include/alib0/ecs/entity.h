#pragma once

#include <cstdint>
#include <format>
#include <iterator>
#include <tuple>
#include <utility>

namespace alib0 {

    /// ECS 模块错误码（以 ErrorXX 命名便于补全，配合 alib0::Error / alib0::Reporter 使用）
    enum class ErrorECS : std::int64_t {
        Ok = 0,
        InvalidEntity = 7001,
        PoolNotFound = 7002,
        ComponentNotFound = 7003,
        DuplicateComponent = 7004
    };

} // namespace alib0

namespace alib0::ecs {

    /// 实体 1-based ID 类型（0 表示空实体）
    using EntityId = std::uint64_t;
    using id_t = EntityId;

    /// 轻量级实体句柄（id + 版本号，防止复用槽位悬空引用）
    struct Entity {
        EntityId id { 0 };
        std::uint32_t version { 0 };

        constexpr Entity() noexcept = default;
        constexpr Entity(EntityId i_id, std::uint32_t i_version = 0) noexcept
            : id(i_id)
            , version(i_version) {}

        [[nodiscard]] constexpr auto operator<=>(const Entity& other) const noexcept {
            return std::tie(id, version) <=> std::tie(other.id, other.version);
        }

        [[nodiscard]] constexpr bool operator==(const Entity& other) const noexcept = default;

        inline constexpr void bump_version() noexcept {
            ++version;
        }

        [[nodiscard]] inline constexpr bool is_null() const noexcept {
            return id == 0;
        }

        [[nodiscard]] inline constexpr bool is_valid() const noexcept {
            return id != 0;
        }

        [[nodiscard]] inline constexpr explicit operator bool() const noexcept {
            return id != 0;
        }

        [[nodiscard]] static inline constexpr Entity null() noexcept {
            return Entity {};
        }

        template<class Context>
        inline Context&& self_forward(Context&& ctx) const {
            std::format_to(std::back_inserter(ctx.cache_str), "Entity({}v{})", id, version);
            return std::move(ctx);
        }
    };

    using entity = Entity;
    using entity_t = Entity;

} // namespace alib0::ecs

template<>
struct std::formatter<alib0::ecs::Entity, char> {
    template<class ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<class FmtContext>
    auto format(const alib0::ecs::Entity& e, FmtContext& ctx) const {
        return std::format_to(ctx.out(), "Entity({}v{})", e.id, e.version);
    }
};
