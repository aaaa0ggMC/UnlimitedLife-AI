#pragma once

#include <alib0/error.h>
#include <alib0/types.h>

#include <cstddef>
#include <cstdint>
#include <memory_resource>

namespace ave0 {

    using alib0::i8;
    using alib0::i16;
    using alib0::i32;
    using alib0::i64;
    using alib0::u8;
    using alib0::u16;
    using alib0::u32;
    using alib0::u64;
    using alib0::usize;
    using alib0::f32;
    using alib0::f64;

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
