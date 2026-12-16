#pragma once

#include <ave0/error.h>
#include <ave0/core/vk_enums.h>

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace ave0 {

    struct Version {
        u16 major { 0 };
        u16 minor { 1 };
        u16 patch { 0 };

        constexpr Version(u16 maj = 0, u16 min = 1, u16 pat = 0) noexcept
            : major(maj), minor(min), patch(pat) {}

        constexpr Version(u32 composed) noexcept { from(composed); }

        [[nodiscard]] constexpr u32 to() const noexcept {
            return VK_MAKE_VERSION(major, minor, patch);
        }
        [[nodiscard]] constexpr u32 to_vk() const noexcept { return to(); }
        [[nodiscard]] static constexpr Version from_vk(u32 composed) noexcept { return Version(composed); }

        constexpr void from(u32 composed) noexcept {
            major = static_cast<u16>(VK_VERSION_MAJOR(composed));
            minor = static_cast<u16>(VK_VERSION_MINOR(composed));
            patch = static_cast<u16>(VK_VERSION_PATCH(composed));
        }

        [[nodiscard]] constexpr bool operator==(const Version&) const noexcept = default;
        [[nodiscard]] constexpr auto operator<=>(const Version&) const noexcept = default;
    };

    struct ApiVersion {
        u8 variant { 0 };
        u8 major { 1 };
        u16 minor { 0 };
        u16 patch { 0 };

        constexpr ApiVersion(u8 var = 0, u8 maj = 1, u16 min = 0, u16 pat = 0) noexcept
            : variant(var), major(maj), minor(min), patch(pat) {}

        constexpr ApiVersion(u32 composed) noexcept { from(composed); }

        [[nodiscard]] constexpr u32 to() const noexcept {
            return VK_MAKE_API_VERSION(variant, major, minor, patch);
        }
        [[nodiscard]] constexpr u32 to_vk() const noexcept { return to(); }
        [[nodiscard]] static constexpr ApiVersion from_vk(u32 composed) noexcept { return ApiVersion(composed); }

        constexpr void from(u32 composed) noexcept {
            variant = static_cast<u8>(VK_API_VERSION_VARIANT(composed));
            major   = static_cast<u8>(VK_API_VERSION_MAJOR(composed));
            minor   = static_cast<u16>(VK_API_VERSION_MINOR(composed));
            patch   = static_cast<u16>(VK_API_VERSION_PATCH(composed));
        }

        [[nodiscard]] constexpr bool operator==(const ApiVersion&) const noexcept = default;
        [[nodiscard]] constexpr auto operator<=>(const ApiVersion&) const noexcept = default;
    };

    /// Vulkan 扩展属性包装
    struct ExtensionProperties {
        std::string name {};
        u32 version { 0 };

        ExtensionProperties() = default;
        explicit ExtensionProperties(const VkExtensionProperties& prop) { from(prop); }
        ExtensionProperties(std::string_view n, u32 ver = 0) : name(n), version(ver) {}

        inline void from(const VkExtensionProperties& prop) {
            name.assign(prop.extensionName, ::strnlen(prop.extensionName, VK_MAX_EXTENSION_NAME_SIZE));
            version = prop.specVersion;
        }

        [[nodiscard]] inline VkExtensionProperties to() const noexcept {
            VkExtensionProperties prop {};
            prop.specVersion = version;
            const std::size_t len = std::min<std::size_t>(VK_MAX_EXTENSION_NAME_SIZE - 1, name.size());
            std::memcpy(prop.extensionName, name.data(), len);
            prop.extensionName[len] = '\0';
            return prop;
        }
    };

    /// Vulkan 验证层属性包装
    struct LayerProperties {
        std::string name {};
        ApiVersion spec_version { 0, 1, 0, 0 };
        u32 implementation_version { 1 };
        std::string description {};

        LayerProperties() = default;
        explicit LayerProperties(const VkLayerProperties& prop) { from(prop); }
        LayerProperties(
            std::string_view n,
            ApiVersion spec_ver = { 0, 1, 0, 0 },
            u32 impl_ver = 1,
            std::string_view desc = {}
        )
            : name(n)
            , spec_version(spec_ver)
            , implementation_version(impl_ver)
            , description(desc) {}

        inline void from(const VkLayerProperties& prop) {
            name.assign(prop.layerName, ::strnlen(prop.layerName, VK_MAX_EXTENSION_NAME_SIZE));
            spec_version.from(prop.specVersion);
            implementation_version = prop.implementationVersion;
            description.assign(prop.description, ::strnlen(prop.description, VK_MAX_DESCRIPTION_SIZE));
        }

        [[nodiscard]] inline VkLayerProperties to() const noexcept {
            VkLayerProperties prop {};
            prop.specVersion = spec_version.to();
            prop.implementationVersion = implementation_version;
            const std::size_t nlen = std::min<std::size_t>(VK_MAX_EXTENSION_NAME_SIZE - 1, name.size());
            std::memcpy(prop.layerName, name.data(), nlen);
            prop.layerName[nlen] = '\0';
            const std::size_t dlen = std::min<std::size_t>(VK_MAX_DESCRIPTION_SIZE - 1, description.size());
            std::memcpy(prop.description, description.data(), dlen);
            prop.description[dlen] = '\0';
            return prop;
        }
    };

    /// 常用 Vulkan API 版本常量（登记于 REGISTRY.md）
    inline constexpr ApiVersion ave0_vk_1_0 = VK_API_VERSION_1_0;
    inline constexpr ApiVersion ave0_vk_1_1 = VK_API_VERSION_1_1;
    inline constexpr ApiVersion ave0_vk_1_2 = VK_API_VERSION_1_2;
    inline constexpr ApiVersion ave0_vk_1_3 = VK_API_VERSION_1_3;
    inline constexpr ApiVersion ave0_vk_1_4 = VK_API_VERSION_1_4;
    /// 标准 Khronos 验证层名称（登记于 REGISTRY.md）
    inline constexpr std::string_view ave0_validation_layer_name = "VK_LAYER_KHRONOS_validation";

} // namespace ave0

template<>
struct std::formatter<ave0::Version, char> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const ave0::Version& v, std::format_context& ctx) const {
        return std::format_to(ctx.out(), "{}.{}.{}", v.major, v.minor, v.patch);
    }
};

template<>
struct std::formatter<ave0::ApiVersion, char> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const ave0::ApiVersion& v, std::format_context& ctx) const {
        if (v.variant == 0) {
            return std::format_to(
                ctx.out(),
                "{}.{}.{}",
                static_cast<unsigned>(v.major),
                v.minor,
                v.patch
            );
        }
        return std::format_to(
            ctx.out(),
            "{}.{}.{}.{}",
            static_cast<unsigned>(v.variant),
            static_cast<unsigned>(v.major),
            v.minor,
            v.patch
        );
    }
};

template<>
struct std::formatter<ave0::ExtensionProperties, char> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const ave0::ExtensionProperties& e, std::format_context& ctx) const {
        return std::format_to(ctx.out(), "{}@{}", e.name, e.version);
    }
};

template<>
struct std::formatter<ave0::LayerProperties, char> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const ave0::LayerProperties& l, std::format_context& ctx) const {
        return std::format_to(ctx.out(), "{}@{}.{}", l.name, l.spec_version, l.implementation_version);
    }
};
