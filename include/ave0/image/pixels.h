#pragma once

#include <ave0/error.h>

#include <alib0/io.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ave0 {

    /// 支持的图像文件编码格式（经 stb_image_write 写入 alib0::IOContext）
    enum class ImageFileFormat : u8 {
        Png = 0,
        Tga = 1,
        Jpg = 2,
        Bmp = 3
    };

    /// 单通道安全读写代理：通道超出实际通道数时，读取返回默认值（RGB=0, A=255），写入安全忽略
    struct ChannelRef {
        u8* ptr { nullptr };
        u8 fallback { 0 };

        constexpr ChannelRef& operator=(u8 v) noexcept {
            if (ptr) *ptr = v;
            return *this;
        }
        [[nodiscard]] constexpr operator u8() const noexcept {
            return ptr ? *ptr : fallback;
        }
    };

    struct ConstChannelRef {
        const u8* ptr { nullptr };
        u8 fallback { 0 };

        [[nodiscard]] constexpr operator u8() const noexcept {
            return ptr ? *ptr : fallback;
        }
    };

    /// 可变像素视图（支持 `p[x][y].r / .g / .b / .a` 统一访问 1/2/3/4 通道）
    struct PixelRef {
        ChannelRef r;
        ChannelRef g;
        ChannelRef b;
        ChannelRef a;
        u8* base { nullptr };
        u8 channels { 0 };

        inline void set(u8 rv, u8 gv = 0, u8 bv = 0, u8 av = 255) noexcept {
            if (channels >= 1) base[0] = rv;
            if (channels >= 2) base[1] = gv;
            if (channels >= 3) base[2] = bv;
            if (channels >= 4) base[3] = av;
        }

        [[nodiscard]] inline u8& operator[](u32 ch) noexcept { return base[ch]; }
        [[nodiscard]] inline const u8& operator[](u32 ch) const noexcept { return base[ch]; }
    };

    /// 只读像素视图
    struct ConstPixelRef {
        ConstChannelRef r;
        ConstChannelRef g;
        ConstChannelRef b;
        ConstChannelRef a;
        const u8* base { nullptr };
        u8 channels { 0 };

        [[nodiscard]] inline u8 operator[](u32 ch) const noexcept { return base[ch]; }
    };

    /// 纯 CPU 2D 像素缓冲（零 Vulkan 依赖，独立于 render 模块，支持 1/2/3/4 通道与 IOContext 编解码）
    class Pixels {
    public:
        struct ColumnProxy {
            Pixels* owner { nullptr };
            u32 x { 0 };

            [[nodiscard]] inline PixelRef operator[](u32 y) noexcept {
                return owner->pixel(x, y);
            }
        };

        struct ConstColumnProxy {
            const Pixels* owner { nullptr };
            u32 x { 0 };

            [[nodiscard]] inline ConstPixelRef operator[](u32 y) const noexcept {
                return owner->pixel(x, y);
            }
        };

        Pixels() noexcept = default;

        /// 构造空白像素缓冲（channels 限制在 1..4，默认全部清零）
        [[nodiscard]] static Pixels create(u32 width, u32 height, u8 channels = 4, u8 fill_byte = 0);

        /// 从已有字节流构造（要求 bytes.size() >= width * height * channels）
        [[nodiscard]] static Pixels from_bytes(
            u32 width,
            u32 height,
            u8 channels,
            std::span<const u8> bytes,
            bool source_bgra = false
        );

        /// 经 alib0::IOContext 解码图像（支持 PNG / JPG / TGA / BMP / HDR 等；desired_channels=0 保留原通道数，1..4 强制转换）
        [[nodiscard]] static Pixels load(
            alib0::IOContext& io,
            u8 desired_channels = 0,
            Reporter rep = Reporter::silent()
        );

        [[nodiscard]] static inline Pixels load(
            alib0::IOContext&& io,
            u8 desired_channels = 0,
            Reporter rep = Reporter::silent()
        ) {
            return load(io, desired_channels, rep);
        }

        /// 将当前像素编码并写入 alib0::IOContext（支持 PNG / TGA / JPG / BMP）
        bool save(
            alib0::IOContext& io,
            ImageFileFormat format = ImageFileFormat::Png,
            int jpg_quality = 90,
            Reporter rep = Reporter::silent()
        ) const;

        inline bool save(
            alib0::IOContext&& io,
            ImageFileFormat format = ImageFileFormat::Png,
            int jpg_quality = 90,
            Reporter rep = Reporter::silent()
        ) const {
            return save(io, format, jpg_quality, rep);
        }

        /// 便捷列优先双下标：`p[x][y].r = 255; p[x][y].g = 128;`
        [[nodiscard]] inline ColumnProxy operator[](u32 x) noexcept { return ColumnProxy { this, x }; }
        [[nodiscard]] inline ConstColumnProxy operator[](u32 x) const noexcept { return ConstColumnProxy { this, x }; }

        /// 直接像素访问
        [[nodiscard]] inline PixelRef pixel(u32 x, u32 y) noexcept {
            u8* p = m_data.data() + (static_cast<usize>(y) * m_width + x) * m_channels;
            return PixelRef {
                .r        = ChannelRef { m_channels >= 1 ? p + 0 : nullptr, 0 },
                .g        = ChannelRef { m_channels >= 2 ? p + 1 : nullptr, 0 },
                .b        = ChannelRef { m_channels >= 3 ? p + 2 : nullptr, 0 },
                .a        = ChannelRef { m_channels >= 4 ? p + 3 : nullptr, 255 },
                .base     = p,
                .channels = m_channels
            };
        }

        [[nodiscard]] inline ConstPixelRef pixel(u32 x, u32 y) const noexcept {
            const u8* p = m_data.data() + (static_cast<usize>(y) * m_width + x) * m_channels;
            return ConstPixelRef {
                .r        = ConstChannelRef { m_channels >= 1 ? p + 0 : nullptr, 0 },
                .g        = ConstChannelRef { m_channels >= 2 ? p + 1 : nullptr, 0 },
                .b        = ConstChannelRef { m_channels >= 3 ? p + 2 : nullptr, 0 },
                .a        = ConstChannelRef { m_channels >= 4 ? p + 3 : nullptr, 255 },
                .base     = p,
                .channels = m_channels
            };
        }

        /// 全图填充颜色（按当前通道数写入对应分量）
        void fill(u8 r, u8 g = 0, u8 b = 0, u8 a = 255) noexcept;

        /// 原地交换 R 与 B 通道（BGRA <-> RGBA 或 BGR <-> RGB，通道数 < 3 时无操作）
        void swap_rb() noexcept;

        /// 转换通道数（1/2/3/4 之间互转：缺失通道补 0，Alpha 补 255）
        [[nodiscard]] Pixels convert_channels(u8 target_channels) const;

        [[nodiscard]] inline bool valid() const noexcept {
            return m_width > 0 && m_height > 0 && m_channels >= 1 && m_channels <= 4 && !m_data.empty();
        }
        [[nodiscard]] inline bool empty() const noexcept { return !valid(); }
        [[nodiscard]] inline u32 width() const noexcept { return m_width; }
        [[nodiscard]] inline u32 height() const noexcept { return m_height; }
        [[nodiscard]] inline u8 channels() const noexcept { return m_channels; }
        [[nodiscard]] inline u32 stride_bytes() const noexcept { return m_width * m_channels; }
        [[nodiscard]] inline usize byte_size() const noexcept { return m_data.size(); }
        [[nodiscard]] inline u8* data() noexcept { return m_data.data(); }
        [[nodiscard]] inline const u8* data() const noexcept { return m_data.data(); }
        [[nodiscard]] inline std::span<u8> span() noexcept { return m_data; }
        [[nodiscard]] inline std::span<const u8> span() const noexcept { return m_data; }

    private:
        u32 m_width { 0 };
        u32 m_height { 0 };
        u8 m_channels { 0 };
        std::vector<u8> m_data {};
    };

} // namespace ave0
