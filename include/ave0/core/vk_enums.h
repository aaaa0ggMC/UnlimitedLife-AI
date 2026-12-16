#pragma once

#include <ave0/error.h>

#include <vulkan/vulkan.h>

#include <concepts>
#include <format>
#include <string_view>
#include <type_traits>

namespace ave0 {

    // ========================================================================
    // 强类型位掩码枚举特征（登记于 REGISTRY.md）
    // ========================================================================

    template<class E>
    inline constexpr bool is_vk_bitmask_enum_v = false;

    template<class E>
    concept VkBitmaskEnum = std::is_enum_v<E> && is_vk_bitmask_enum_v<E>;

    template<VkBitmaskEnum E>
    [[nodiscard]] constexpr E operator|(E a, E b) noexcept {
        using U = std::underlying_type_t<E>;
        return static_cast<E>(static_cast<U>(a) | static_cast<U>(b));
    }

    template<VkBitmaskEnum E>
    [[nodiscard]] constexpr E operator&(E a, E b) noexcept {
        using U = std::underlying_type_t<E>;
        return static_cast<E>(static_cast<U>(a) & static_cast<U>(b));
    }

    template<VkBitmaskEnum E>
    [[nodiscard]] constexpr E operator^(E a, E b) noexcept {
        using U = std::underlying_type_t<E>;
        return static_cast<E>(static_cast<U>(a) ^ static_cast<U>(b));
    }

    template<VkBitmaskEnum E>
    [[nodiscard]] constexpr E operator~(E a) noexcept {
        using U = std::underlying_type_t<E>;
        return static_cast<E>(~static_cast<U>(a));
    }

    template<VkBitmaskEnum E>
    constexpr E& operator|=(E& a, E b) noexcept {
        a = a | b;
        return a;
    }

    template<VkBitmaskEnum E>
    constexpr E& operator&=(E& a, E b) noexcept {
        a = a & b;
        return a;
    }

    template<VkBitmaskEnum E>
    [[nodiscard]] constexpr bool has_flag(E mask, E bit) noexcept {
        using U = std::underlying_type_t<E>;
        return (static_cast<U>(mask) & static_cast<U>(bit)) == static_cast<U>(bit);
    }

    template<VkBitmaskEnum E>
    [[nodiscard]] constexpr bool any_flag(E mask, E bits) noexcept {
        using U = std::underlying_type_t<E>;
        return (static_cast<U>(mask) & static_cast<U>(bits)) != 0;
    }

    // ========================================================================
    // 零开销双向兼容字段包装（同时接受 ave0 内置 enum 与原生 Vulkan Vk* 值）
    // ========================================================================

    template<class EnumT, class VkT>
    struct VkEnumField {
        VkT raw {};

        constexpr VkEnumField() noexcept = default;
        constexpr VkEnumField(VkT v) noexcept : raw(v) {}
        constexpr VkEnumField(EnumT v) noexcept : raw(static_cast<VkT>(v)) {}

        [[nodiscard]] constexpr VkT vk() const noexcept { return raw; }
        [[nodiscard]] constexpr EnumT value() const noexcept { return static_cast<EnumT>(raw); }

        [[nodiscard]] constexpr operator VkT() const noexcept { return raw; }
        [[nodiscard]] constexpr explicit operator EnumT() const noexcept { return static_cast<EnumT>(raw); }

        [[nodiscard]] friend constexpr bool operator==(const VkEnumField& a, const VkEnumField& b) noexcept {
            return a.raw == b.raw;
        }
        [[nodiscard]] friend constexpr bool operator==(const VkEnumField& a, EnumT b) noexcept {
            return a.raw == static_cast<VkT>(b);
        }
        [[nodiscard]] friend constexpr bool operator==(const VkEnumField& a, VkT b) noexcept {
            return a.raw == b;
        }
    };

    // ========================================================================
    // 核心 Vulkan 枚举封装（与原生 Vk* 数值 1:1 对应，零转换开销）
    // ========================================================================

    enum class Format : std::underlying_type_t<VkFormat> {
        Undefined         = VK_FORMAT_UNDEFINED,

        R8Unorm           = VK_FORMAT_R8_UNORM,
        R8Snorm           = VK_FORMAT_R8_SNORM,
        R8Uint            = VK_FORMAT_R8_UINT,
        R8Sint            = VK_FORMAT_R8_SINT,
        R8Srgb            = VK_FORMAT_R8_SRGB,

        R8G8Unorm         = VK_FORMAT_R8G8_UNORM,
        R8G8Snorm         = VK_FORMAT_R8G8_SNORM,
        R8G8Uint          = VK_FORMAT_R8G8_UINT,
        R8G8Sint          = VK_FORMAT_R8G8_SINT,
        R8G8Srgb          = VK_FORMAT_R8G8_SRGB,

        R8G8B8Unorm       = VK_FORMAT_R8G8B8_UNORM,
        R8G8B8Srgb        = VK_FORMAT_R8G8B8_SRGB,
        B8G8R8Unorm       = VK_FORMAT_B8G8R8_UNORM,
        B8G8R8Srgb        = VK_FORMAT_B8G8R8_SRGB,

        R8G8B8A8Unorm     = VK_FORMAT_R8G8B8A8_UNORM,
        R8G8B8A8Snorm     = VK_FORMAT_R8G8B8A8_SNORM,
        R8G8B8A8Uint      = VK_FORMAT_R8G8B8A8_UINT,
        R8G8B8A8Sint      = VK_FORMAT_R8G8B8A8_SINT,
        R8G8B8A8Srgb      = VK_FORMAT_R8G8B8A8_SRGB,

        B8G8R8A8Unorm     = VK_FORMAT_B8G8R8A8_UNORM,
        B8G8R8A8Snorm     = VK_FORMAT_B8G8R8A8_SNORM,
        B8G8R8A8Srgb      = VK_FORMAT_B8G8R8A8_SRGB,

        A2R10G10B10Unorm  = VK_FORMAT_A2R10G10B10_UNORM_PACK32,
        A2B10G10R10Unorm  = VK_FORMAT_A2B10G10R10_UNORM_PACK32,
        B10G11R11Ufloat   = VK_FORMAT_B10G11R11_UFLOAT_PACK32,

        R16Unorm          = VK_FORMAT_R16_UNORM,
        R16Snorm          = VK_FORMAT_R16_SNORM,
        R16Uint           = VK_FORMAT_R16_UINT,
        R16Sint           = VK_FORMAT_R16_SINT,
        R16Sfloat         = VK_FORMAT_R16_SFLOAT,

        R16G16Unorm       = VK_FORMAT_R16G16_UNORM,
        R16G16Snorm       = VK_FORMAT_R16G16_SNORM,
        R16G16Uint        = VK_FORMAT_R16G16_UINT,
        R16G16Sint        = VK_FORMAT_R16G16_SINT,
        R16G16Sfloat      = VK_FORMAT_R16G16_SFLOAT,

        R16G16B16A16Unorm  = VK_FORMAT_R16G16B16A16_UNORM,
        R16G16B16A16Snorm  = VK_FORMAT_R16G16B16A16_SNORM,
        R16G16B16A16Uint   = VK_FORMAT_R16G16B16A16_UINT,
        R16G16B16A16Sint   = VK_FORMAT_R16G16B16A16_SINT,
        R16G16B16A16Sfloat = VK_FORMAT_R16G16B16A16_SFLOAT,

        R32Uint           = VK_FORMAT_R32_UINT,
        R32Sint           = VK_FORMAT_R32_SINT,
        R32Sfloat         = VK_FORMAT_R32_SFLOAT,

        R32G32Uint        = VK_FORMAT_R32G32_UINT,
        R32G32Sint        = VK_FORMAT_R32G32_SINT,
        R32G32Sfloat      = VK_FORMAT_R32G32_SFLOAT,

        R32G32B32Uint     = VK_FORMAT_R32G32B32_UINT,
        R32G32B32Sint     = VK_FORMAT_R32G32B32_SINT,
        R32G32B32Sfloat   = VK_FORMAT_R32G32B32_SFLOAT,

        R32G32B32A32Uint   = VK_FORMAT_R32G32B32A32_UINT,
        R32G32B32A32Sint   = VK_FORMAT_R32G32B32A32_SINT,
        R32G32B32A32Sfloat = VK_FORMAT_R32G32B32A32_SFLOAT,

        D16Unorm          = VK_FORMAT_D16_UNORM,
        D32Sfloat         = VK_FORMAT_D32_SFLOAT,
        S8Uint            = VK_FORMAT_S8_UINT,
        D16UnormS8Uint    = VK_FORMAT_D16_UNORM_S8_UINT,
        D24UnormS8Uint    = VK_FORMAT_D24_UNORM_S8_UINT,
        D32SfloatS8Uint   = VK_FORMAT_D32_SFLOAT_S8_UINT
    };

    enum class ImageType : std::underlying_type_t<VkImageType> {
        D1 = VK_IMAGE_TYPE_1D,
        D2 = VK_IMAGE_TYPE_2D,
        D3 = VK_IMAGE_TYPE_3D
    };

    enum class ImageViewType : std::underlying_type_t<VkImageViewType> {
        D1        = VK_IMAGE_VIEW_TYPE_1D,
        D2        = VK_IMAGE_VIEW_TYPE_2D,
        D3        = VK_IMAGE_VIEW_TYPE_3D,
        Cube      = VK_IMAGE_VIEW_TYPE_CUBE,
        D1Array   = VK_IMAGE_VIEW_TYPE_1D_ARRAY,
        D2Array   = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
        CubeArray = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY
    };

    enum class ImageTiling : std::underlying_type_t<VkImageTiling> {
        Optimal = VK_IMAGE_TILING_OPTIMAL,
        Linear  = VK_IMAGE_TILING_LINEAR
    };

    enum class ImageLayout : std::underlying_type_t<VkImageLayout> {
        Undefined              = VK_IMAGE_LAYOUT_UNDEFINED,
        General                = VK_IMAGE_LAYOUT_GENERAL,
        ColorAttachment        = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        DepthStencilAttachment = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        DepthStencilReadOnly   = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        ShaderReadOnly         = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        TransferSrc            = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        TransferDst            = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        PresentSrc             = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
    };

    enum class Filter : std::underlying_type_t<VkFilter> {
        Nearest = VK_FILTER_NEAREST,
        Linear  = VK_FILTER_LINEAR
    };

    enum class SamplerMipmapMode : std::underlying_type_t<VkSamplerMipmapMode> {
        Nearest = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        Linear  = VK_SAMPLER_MIPMAP_MODE_LINEAR
    };

    enum class AddressMode : std::underlying_type_t<VkSamplerAddressMode> {
        Repeat            = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        MirroredRepeat    = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
        ClampToEdge       = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        ClampToBorder     = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        MirrorClampToEdge = VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE
    };

    enum class BorderColor : std::underlying_type_t<VkBorderColor> {
        FloatTransparentBlack = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
        IntTransparentBlack   = VK_BORDER_COLOR_INT_TRANSPARENT_BLACK,
        FloatOpaqueBlack      = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK,
        IntOpaqueBlack        = VK_BORDER_COLOR_INT_OPAQUE_BLACK,
        FloatOpaqueWhite      = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
        IntOpaqueWhite        = VK_BORDER_COLOR_INT_OPAQUE_WHITE
    };

    enum class CompareOp : std::underlying_type_t<VkCompareOp> {
        Never          = VK_COMPARE_OP_NEVER,
        Less           = VK_COMPARE_OP_LESS,
        Equal          = VK_COMPARE_OP_EQUAL,
        LessOrEqual    = VK_COMPARE_OP_LESS_OR_EQUAL,
        Greater        = VK_COMPARE_OP_GREATER,
        NotEqual       = VK_COMPARE_OP_NOT_EQUAL,
        GreaterOrEqual = VK_COMPARE_OP_GREATER_OR_EQUAL,
        Always         = VK_COMPARE_OP_ALWAYS
    };

    enum class PrimitiveTopology : std::underlying_type_t<VkPrimitiveTopology> {
        PointList     = VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
        LineList      = VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
        LineStrip     = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP,
        TriangleList  = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        TriangleStrip = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        TriangleFan   = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN,
        PatchList     = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST
    };

    enum class PolygonMode : std::underlying_type_t<VkPolygonMode> {
        Fill  = VK_POLYGON_MODE_FILL,
        Line  = VK_POLYGON_MODE_LINE,
        Point = VK_POLYGON_MODE_POINT
    };

    enum class FrontFace : std::underlying_type_t<VkFrontFace> {
        CounterClockwise = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        Clockwise        = VK_FRONT_FACE_CLOCKWISE
    };

    enum class IndexType : std::underlying_type_t<VkIndexType> {
        Uint16 = VK_INDEX_TYPE_UINT16,
        Uint32 = VK_INDEX_TYPE_UINT32,
        Uint8  = VK_INDEX_TYPE_UINT8_KHR
    };

    enum class DescriptorType : std::underlying_type_t<VkDescriptorType> {
        Sampler              = VK_DESCRIPTOR_TYPE_SAMPLER,
        CombinedImageSampler = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        SampledImage         = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        StorageImage         = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        UniformTexelBuffer   = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,
        StorageTexelBuffer   = VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
        UniformBuffer        = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        StorageBuffer        = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        UniformBufferDynamic = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
        StorageBufferDynamic = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC,
        InputAttachment      = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT
    };

    enum class PresentMode : std::underlying_type_t<VkPresentModeKHR> {
        Immediate   = VK_PRESENT_MODE_IMMEDIATE_KHR,
        Mailbox     = VK_PRESENT_MODE_MAILBOX_KHR,
        Fifo        = VK_PRESENT_MODE_FIFO_KHR,
        FifoRelaxed = VK_PRESENT_MODE_FIFO_RELAXED_KHR
    };

    enum class SampleCount : std::underlying_type_t<VkSampleCountFlagBits> {
        S1  = VK_SAMPLE_COUNT_1_BIT,
        S2  = VK_SAMPLE_COUNT_2_BIT,
        S4  = VK_SAMPLE_COUNT_4_BIT,
        S8  = VK_SAMPLE_COUNT_8_BIT,
        S16 = VK_SAMPLE_COUNT_16_BIT,
        S32 = VK_SAMPLE_COUNT_32_BIT,
        S64 = VK_SAMPLE_COUNT_64_BIT
    };

    enum class VertexInputRate : std::underlying_type_t<VkVertexInputRate> {
        Vertex   = VK_VERTEX_INPUT_RATE_VERTEX,
        Instance = VK_VERTEX_INPUT_RATE_INSTANCE
    };

    // ========================================================================
    // 强类型位掩码枚举（支持 | & ^ ~ 与 has_flag / any_flag）
    // ========================================================================

    enum class BufferUsage : VkBufferUsageFlags {
        None               = 0,
        TransferSrc        = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        TransferDst        = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        UniformTexelBuffer = VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT,
        StorageTexelBuffer = VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT,
        Uniform            = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        Storage            = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        Index              = VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        Vertex             = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        Indirect           = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
        DeviceAddress      = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT
    };
    template<> inline constexpr bool is_vk_bitmask_enum_v<BufferUsage> = true;

    enum class ImageUsage : VkImageUsageFlags {
        None                   = 0,
        TransferSrc            = VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        TransferDst            = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        Sampled                = VK_IMAGE_USAGE_SAMPLED_BIT,
        Storage                = VK_IMAGE_USAGE_STORAGE_BIT,
        ColorAttachment        = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        DepthStencilAttachment = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        TransientAttachment    = VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
        InputAttachment        = VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT
    };
    template<> inline constexpr bool is_vk_bitmask_enum_v<ImageUsage> = true;

    enum class ImageAspect : VkImageAspectFlags {
        None         = 0,
        Color        = VK_IMAGE_ASPECT_COLOR_BIT,
        Depth        = VK_IMAGE_ASPECT_DEPTH_BIT,
        Stencil      = VK_IMAGE_ASPECT_STENCIL_BIT,
        DepthStencil = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT
    };
    template<> inline constexpr bool is_vk_bitmask_enum_v<ImageAspect> = true;

    enum class ImageCreateFlag : VkImageCreateFlags {
        None              = 0,
        MutableFormat     = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT,
        CubeCompatible    = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
        D2ArrayCompatible = VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT
    };
    template<> inline constexpr bool is_vk_bitmask_enum_v<ImageCreateFlag> = true;

    enum class ShaderStage : VkShaderStageFlags {
        None        = 0,
        Vertex      = VK_SHADER_STAGE_VERTEX_BIT,
        TessControl = VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
        TessEval    = VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT,
        Geometry    = VK_SHADER_STAGE_GEOMETRY_BIT,
        Fragment    = VK_SHADER_STAGE_FRAGMENT_BIT,
        Compute     = VK_SHADER_STAGE_COMPUTE_BIT,
        AllGraphics = VK_SHADER_STAGE_ALL_GRAPHICS,
        All         = VK_SHADER_STAGE_ALL
    };
    template<> inline constexpr bool is_vk_bitmask_enum_v<ShaderStage> = true;

    enum class PipelineStage : VkPipelineStageFlags {
        None                  = 0,
        TopOfPipe             = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        DrawIndirect          = VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
        VertexInput           = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
        VertexShader          = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
        FragmentShader        = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        EarlyFragmentTests    = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
        LateFragmentTests     = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        ColorAttachmentOutput = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        ComputeShader         = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        Transfer              = VK_PIPELINE_STAGE_TRANSFER_BIT,
        BottomOfPipe          = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        Host                  = VK_PIPELINE_STAGE_HOST_BIT,
        AllGraphics           = VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,
        AllCommands           = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
    };
    template<> inline constexpr bool is_vk_bitmask_enum_v<PipelineStage> = true;

    enum class AccessFlag : VkAccessFlags {
        None                 = 0,
        IndirectCommandRead  = VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
        IndexRead            = VK_ACCESS_INDEX_READ_BIT,
        VertexAttributeRead  = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,
        UniformRead          = VK_ACCESS_UNIFORM_READ_BIT,
        ShaderRead           = VK_ACCESS_SHADER_READ_BIT,
        ShaderWrite          = VK_ACCESS_SHADER_WRITE_BIT,
        ColorAttachmentRead  = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT,
        ColorAttachmentWrite = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        DepthStencilRead     = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
        DepthStencilWrite    = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        TransferRead         = VK_ACCESS_TRANSFER_READ_BIT,
        TransferWrite        = VK_ACCESS_TRANSFER_WRITE_BIT,
        HostRead             = VK_ACCESS_HOST_READ_BIT,
        HostWrite            = VK_ACCESS_HOST_WRITE_BIT,
        MemoryRead           = VK_ACCESS_MEMORY_READ_BIT,
        MemoryWrite          = VK_ACCESS_MEMORY_WRITE_BIT
    };
    template<> inline constexpr bool is_vk_bitmask_enum_v<AccessFlag> = true;

    enum class CullMode : VkCullModeFlags {
        None         = VK_CULL_MODE_NONE,
        Front        = VK_CULL_MODE_FRONT_BIT,
        Back         = VK_CULL_MODE_BACK_BIT,
        FrontAndBack = VK_CULL_MODE_FRONT_AND_BACK
    };
    template<> inline constexpr bool is_vk_bitmask_enum_v<CullMode> = true;

    enum class QueueFlag : VkQueueFlags {
        None          = 0,
        Graphics      = VK_QUEUE_GRAPHICS_BIT,
        Compute       = VK_QUEUE_COMPUTE_BIT,
        Transfer      = VK_QUEUE_TRANSFER_BIT,
        SparseBinding = VK_QUEUE_SPARSE_BINDING_BIT
    };
    template<> inline constexpr bool is_vk_bitmask_enum_v<QueueFlag> = true;

    enum class FormatFeature : VkFormatFeatureFlags {
        None                     = 0,
        SampledImage             = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT,
        StorageImage             = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT,
        ColorAttachment          = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT,
        ColorAttachmentBlend     = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT,
        DepthStencilAttachment   = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT,
        BlitSrc                  = VK_FORMAT_FEATURE_BLIT_SRC_BIT,
        BlitDst                  = VK_FORMAT_FEATURE_BLIT_DST_BIT,
        SampledImageFilterLinear = VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT,
        TransferSrc              = VK_FORMAT_FEATURE_TRANSFER_SRC_BIT,
        TransferDst              = VK_FORMAT_FEATURE_TRANSFER_DST_BIT
    };
    template<> inline constexpr bool is_vk_bitmask_enum_v<FormatFeature> = true;

    // ========================================================================
    // 显式 to_vk / from_vk 互转工具
    // ========================================================================

    [[nodiscard]] constexpr VkFormat              to_vk(Format v)            noexcept { return static_cast<VkFormat>(v); }
    [[nodiscard]] constexpr VkImageType           to_vk(ImageType v)         noexcept { return static_cast<VkImageType>(v); }
    [[nodiscard]] constexpr VkImageViewType       to_vk(ImageViewType v)     noexcept { return static_cast<VkImageViewType>(v); }
    [[nodiscard]] constexpr VkImageTiling         to_vk(ImageTiling v)       noexcept { return static_cast<VkImageTiling>(v); }
    [[nodiscard]] constexpr VkImageLayout         to_vk(ImageLayout v)       noexcept { return static_cast<VkImageLayout>(v); }
    [[nodiscard]] constexpr VkFilter              to_vk(Filter v)            noexcept { return static_cast<VkFilter>(v); }
    [[nodiscard]] constexpr VkSamplerMipmapMode   to_vk(SamplerMipmapMode v) noexcept { return static_cast<VkSamplerMipmapMode>(v); }
    [[nodiscard]] constexpr VkSamplerAddressMode  to_vk(AddressMode v)       noexcept { return static_cast<VkSamplerAddressMode>(v); }
    [[nodiscard]] constexpr VkBorderColor         to_vk(BorderColor v)       noexcept { return static_cast<VkBorderColor>(v); }
    [[nodiscard]] constexpr VkCompareOp           to_vk(CompareOp v)         noexcept { return static_cast<VkCompareOp>(v); }
    [[nodiscard]] constexpr VkPrimitiveTopology   to_vk(PrimitiveTopology v) noexcept { return static_cast<VkPrimitiveTopology>(v); }
    [[nodiscard]] constexpr VkPolygonMode         to_vk(PolygonMode v)       noexcept { return static_cast<VkPolygonMode>(v); }
    [[nodiscard]] constexpr VkFrontFace           to_vk(FrontFace v)         noexcept { return static_cast<VkFrontFace>(v); }
    [[nodiscard]] constexpr VkIndexType           to_vk(IndexType v)         noexcept { return static_cast<VkIndexType>(v); }
    [[nodiscard]] constexpr VkDescriptorType      to_vk(DescriptorType v)    noexcept { return static_cast<VkDescriptorType>(v); }
    [[nodiscard]] constexpr VkPresentModeKHR      to_vk(PresentMode v)       noexcept { return static_cast<VkPresentModeKHR>(v); }
    [[nodiscard]] constexpr VkSampleCountFlagBits to_vk(SampleCount v)       noexcept { return static_cast<VkSampleCountFlagBits>(v); }
    [[nodiscard]] constexpr VkVertexInputRate     to_vk(VertexInputRate v)   noexcept { return static_cast<VkVertexInputRate>(v); }
    [[nodiscard]] constexpr VkBufferUsageFlags    to_vk(BufferUsage v)       noexcept { return static_cast<VkBufferUsageFlags>(v); }
    [[nodiscard]] constexpr VkImageUsageFlags     to_vk(ImageUsage v)        noexcept { return static_cast<VkImageUsageFlags>(v); }
    [[nodiscard]] constexpr VkImageAspectFlags    to_vk(ImageAspect v)       noexcept { return static_cast<VkImageAspectFlags>(v); }
    [[nodiscard]] constexpr VkImageCreateFlags    to_vk(ImageCreateFlag v)   noexcept { return static_cast<VkImageCreateFlags>(v); }
    [[nodiscard]] constexpr VkShaderStageFlags    to_vk(ShaderStage v)       noexcept { return static_cast<VkShaderStageFlags>(v); }
    [[nodiscard]] constexpr VkPipelineStageFlags  to_vk(PipelineStage v)     noexcept { return static_cast<VkPipelineStageFlags>(v); }
    [[nodiscard]] constexpr VkAccessFlags         to_vk(AccessFlag v)        noexcept { return static_cast<VkAccessFlags>(v); }
    [[nodiscard]] constexpr VkCullModeFlags       to_vk(CullMode v)          noexcept { return static_cast<VkCullModeFlags>(v); }
    [[nodiscard]] constexpr VkQueueFlags          to_vk(QueueFlag v)         noexcept { return static_cast<VkQueueFlags>(v); }
    [[nodiscard]] constexpr VkFormatFeatureFlags  to_vk(FormatFeature v)     noexcept { return static_cast<VkFormatFeatureFlags>(v); }

    template<class EnumT, class VkT>
    [[nodiscard]] constexpr EnumT from_vk(VkT v) noexcept {
        return static_cast<EnumT>(v);
    }

    // ========================================================================
    // 常用字段别名（同时支持 ave0 内置 enum 与原生 Vk* 隐式赋值）
    // ========================================================================

    using FormatField          = VkEnumField<Format, VkFormat>;
    using ImageTypeField       = VkEnumField<ImageType, VkImageType>;
    using ImageViewTypeField   = VkEnumField<ImageViewType, VkImageViewType>;
    using ImageTilingField     = VkEnumField<ImageTiling, VkImageTiling>;
    using ImageLayoutField     = VkEnumField<ImageLayout, VkImageLayout>;
    using FilterField          = VkEnumField<Filter, VkFilter>;
    using MipmapModeField      = VkEnumField<SamplerMipmapMode, VkSamplerMipmapMode>;
    using AddressModeField     = VkEnumField<AddressMode, VkSamplerAddressMode>;
    using BorderColorField     = VkEnumField<BorderColor, VkBorderColor>;
    using CompareOpField       = VkEnumField<CompareOp, VkCompareOp>;
    using TopologyField        = VkEnumField<PrimitiveTopology, VkPrimitiveTopology>;
    using PolygonModeField     = VkEnumField<PolygonMode, VkPolygonMode>;
    using FrontFaceField       = VkEnumField<FrontFace, VkFrontFace>;
    using SampleCountField     = VkEnumField<SampleCount, VkSampleCountFlagBits>;
    using BufferUsageField     = VkEnumField<BufferUsage, VkBufferUsageFlags>;
    using ImageUsageField      = VkEnumField<ImageUsage, VkImageUsageFlags>;
    using ImageAspectField     = VkEnumField<ImageAspect, VkImageAspectFlags>;
    using ImageCreateFlagField = VkEnumField<ImageCreateFlag, VkImageCreateFlags>;
    using ShaderStageField     = VkEnumField<ShaderStage, VkShaderStageFlags>;
    using PipelineStageField   = VkEnumField<PipelineStage, VkPipelineStageFlags>;
    using AccessFlagField      = VkEnumField<AccessFlag, VkAccessFlags>;
    using CullModeField        = VkEnumField<CullMode, VkCullModeFlags>;
    using QueueFlagField       = VkEnumField<QueueFlag, VkQueueFlags>;
    using FormatFeatureField   = VkEnumField<FormatFeature, VkFormatFeatureFlags>;

    [[nodiscard]] constexpr std::string_view to_string(Format fmt) noexcept {
        switch (fmt) {
        case Format::Undefined:          return "Undefined";
        case Format::R8Unorm:            return "R8Unorm";
        case Format::R8Srgb:             return "R8Srgb";
        case Format::R8G8Unorm:          return "R8G8Unorm";
        case Format::R8G8B8A8Unorm:      return "R8G8B8A8Unorm";
        case Format::R8G8B8A8Srgb:       return "R8G8B8A8Srgb";
        case Format::B8G8R8A8Unorm:      return "B8G8R8A8Unorm";
        case Format::B8G8R8A8Srgb:       return "B8G8R8A8Srgb";
        case Format::R16Sfloat:          return "R16Sfloat";
        case Format::R16G16Sfloat:       return "R16G16Sfloat";
        case Format::R16G16B16A16Sfloat: return "R16G16B16A16Sfloat";
        case Format::R32Sfloat:          return "R32Sfloat";
        case Format::R32G32Sfloat:       return "R32G32Sfloat";
        case Format::R32G32B32Sfloat:    return "R32G32B32Sfloat";
        case Format::R32G32B32A32Sfloat: return "R32G32B32A32Sfloat";
        case Format::D16Unorm:           return "D16Unorm";
        case Format::D32Sfloat:          return "D32Sfloat";
        case Format::D24UnormS8Uint:     return "D24UnormS8Uint";
        case Format::D32SfloatS8Uint:    return "D32SfloatS8Uint";
        default:                         return "Format(other)";
        }
    }

    [[nodiscard]] constexpr std::string_view to_string(PresentMode mode) noexcept {
        switch (mode) {
        case PresentMode::Immediate:   return "Immediate";
        case PresentMode::Mailbox:     return "Mailbox";
        case PresentMode::Fifo:        return "Fifo";
        case PresentMode::FifoRelaxed: return "FifoRelaxed";
        default:                       return "PresentMode(other)";
        }
    }

} // namespace ave0

template<>
struct std::formatter<ave0::Format> : std::formatter<std::string_view> {
    auto format(ave0::Format fmt, auto& ctx) const {
        return std::formatter<std::string_view>::format(ave0::to_string(fmt), ctx);
    }
};

template<>
struct std::formatter<ave0::PresentMode> : std::formatter<std::string_view> {
    auto format(ave0::PresentMode mode, auto& ctx) const {
        return std::formatter<std::string_view>::format(ave0::to_string(mode), ctx);
    }
};
