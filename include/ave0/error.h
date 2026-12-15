#pragma once

#include <alib0/error.h>

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory_resource>

namespace ave0 {

    using i8    = std::int8_t;
    using i16   = std::int16_t;
    using i32   = std::int32_t;
    using i64   = std::int64_t;
    using u8    = std::uint8_t;
    using u16   = std::uint16_t;
    using u32   = std::uint32_t;
    using u64   = std::uint64_t;
    using usize = std::size_t;
    using f32   = float;
    using f64   = double;

    using glm::vec2;
    using glm::vec3;
    using glm::vec4;
    using glm::dvec2;
    using glm::dvec3;
    using glm::dvec4;
    using glm::ivec2;
    using glm::ivec3;
    using glm::ivec4;
    using glm::uvec2;
    using glm::uvec3;
    using glm::uvec4;
    using glm::mat2;
    using glm::mat3;
    using glm::mat4;

    using alib0::Error;
    using alib0::Reporter;

    /// AVE0 图形引擎专有错误码（码段 20xxx，统一接入 alib0::Error / Reporter）
    enum class ErrorAve : std::int64_t {
        Ok = 0,
        NotInMainThread          = 20001,
        WindowInitFailed         = 20002,
        AlreadyCreated           = 20003,
        InvalidArgument          = 20004,
        VkCreateInstance         = 20005,
        VkCreateDebugMessenger   = 20006,
        VkCreateSurface          = 20007,
        VkSelectPhysicalDevice   = 20008,
        VkCreateDevice           = 20009,
        VkCreateSwapchain        = 20010,
        VkCreateSyncObjects      = 20011,
        VkCreateRenderPass       = 20012,
        VkCreateFramebuffer      = 20013,
        VkCreatePipelineLayout   = 20014,
        VkCreateGraphicsPipeline = 20015,
        VkCreateComputePipeline  = 20016,
        VkCreateShaderModule     = 20017,
        VkCreateCommandPool      = 20018,
        VkAllocateCommandBuffers = 20019,
        VkDrawFrame              = 20020,
        VkCreateImage            = 20021,
        VkCreateImageView        = 20022,
        VkImageUpload            = 20023,
        VkCreateSampler          = 20024,
        VkCreateBuffer           = 20025,
        VkMapBuffer              = 20026,
        VkCreateDescriptorPool   = 20027,
        VkCreateDescriptorLayout = 20028,
        VkCreateQueryPool        = 20029,
        InvalidVertexLayout      = 20030,
        InvalidConstantLayout    = 20031,
        InvalidShaderLayout      = 20032,
        ShapeLoadFailed          = 20033,
        ProfileStageFailed       = 20034,
        NotSupported             = 20035
    };

} // namespace ave0
