#include <vine/imaging/Image.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>

VN_IMAGING_NS_BEGIN

namespace
{

/**
 * @brief Clamps a mip index into the levels an image actually has.
 *
 * @param mip       Requested mip level.
 * @param mip_count Number of levels the image has.
 * @return A level index inside `[0, mip_count - 1]`.
 */
std::size_t clampedMip(int mip, int mip_count) noexcept
{
    if (mip <= 0) {
        return 0;
    }

    const int last = mip_count - 1;
    return (mip >= last) ? static_cast<std::size_t>(last) : static_cast<std::size_t>(mip);
}

/**
 * @brief Gets the byte size of one mip level.
 *
 * Rows are packed with no padding, so a level is simply its pixel count times the pixel size.
 *
 * @param width  Width of the level in pixels.
 * @param height Height of the level in pixels.
 * @param format Byte layout of one pixel.
 * @return The level's size in bytes.
 */
std::size_t levelByteSize(int width, int height, PixelFormat format) noexcept
{
    return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * bytesPerPixel(format);
}

} // namespace

VN_OBJECT_META_IMPL(Image, vn::Object);

int Image::mipCapacity(int width, int height) noexcept
{
    if (width <= 0 || height <= 0) {
        return 0;
    }

    int levels = 1;
    int extent = (width > height) ? width : height;
    while (extent > 1) {
        extent >>= 1;
        ++levels;
    }

    return levels;
}

Image::Image(int width, int height, PixelFormat format, int mip_count)
  : width_(width)
  , height_(height)
  , format_(format)
  , mip_count_(mip_count)
{
    if (width <= 0 || height <= 0) {
        throw std::invalid_argument("Image: width and height must be positive");
    }

    if (bytesPerPixel(format) == 0) {
        throw std::invalid_argument("Image: not a pixel layout (PixelFormat::Unknown or out of range)");
    }

    if (mip_count < 1 || mip_count > mipCapacity(width, height)) {
        throw std::invalid_argument("Image: mip count must lie in [1, mipCapacity(width, height)]");
    }

    mip_offsets_.reserve(static_cast<std::size_t>(mip_count) + 1);

    std::size_t offset = 0;
    for (int mip = 0; mip < mip_count_; ++mip) {
        mip_offsets_.push_back(offset);
        offset += levelByteSize(mipWidth(mip), mipHeight(mip), format_);
    }

    // Sentinel: end of the last level, so a level's size is a difference of two offsets.
    mip_offsets_.push_back(offset);

    // Value-initialised, so every pixel starts as zero bytes.
    pixels_.resize(offset);
}

int Image::width() const noexcept
{
    return width_;
}

int Image::height() const noexcept
{
    return height_;
}

PixelFormat Image::format() const noexcept
{
    return format_;
}

int Image::mipCount() const noexcept
{
    return mip_count_;
}

int Image::mipWidth(int mip) const noexcept
{
    const int level  = static_cast<int>(clampedMip(mip, mip_count_));
    const int extent = width_ >> level;
    return (extent > 0) ? extent : 1;
}

int Image::mipHeight(int mip) const noexcept
{
    const int level  = static_cast<int>(clampedMip(mip, mip_count_));
    const int extent = height_ >> level;
    return (extent > 0) ? extent : 1;
}

std::size_t Image::mipByteSize(int mip) const noexcept
{
    const std::size_t level = clampedMip(mip, mip_count_);
    return mip_offsets_[level + 1] - mip_offsets_[level];
}

std::span<std::byte> Image::mipData(int mip) noexcept
{
    const std::size_t level = clampedMip(mip, mip_count_);
    const std::size_t begin = mip_offsets_[level];
    const std::size_t end   = mip_offsets_[level + 1];
    return std::span<std::byte>(pixels_.data() + begin, end - begin);
}

std::span<const std::byte> Image::mipData(int mip) const noexcept
{
    const std::size_t level = clampedMip(mip, mip_count_);
    const std::size_t begin = mip_offsets_[level];
    const std::size_t end   = mip_offsets_[level + 1];
    return std::span<const std::byte>(pixels_.data() + begin, end - begin);
}

std::size_t Image::totalByteSize() const noexcept
{
    return mip_offsets_.back();
}

namespace
{

/// @brief How one colour format stores its channels, for the mip-chain box filter.
enum class MipSample : std::uint8_t
{
    Unorm8,    ///< 8-bit UNORM channels.
    HalfFloat, ///< 16-bit IEEE half floats.
    Float32,   ///< 32-bit floats.
};

struct MipPixelLayout {
    int       channels{ 0 };               ///< Channels per pixel.
    MipSample sample{ MipSample::Unorm8 }; ///< How one channel is stored.
    bool      bgra{ false };               ///< Channel bytes are B, G, R, A (otherwise R, G, B, A).
    bool      srgb{ false };               ///< RGB channels are sRGB-encoded (UNORM formats only).
};

/// @brief One decoded pixel's linear channels (only the first `channels` entries are meaningful).
using MipTexel = std::array<float, 4>;

/** @brief The layout facts of one colour format, or channels == 0 for a depth/Unknown format. */
[[nodiscard]] constexpr MipPixelLayout mipLayoutOf(PixelFormat format) noexcept
{
    switch (format) {
    case PixelFormat::Unknown:
    case PixelFormat::D16Unorm:
    case PixelFormat::D24UnormS8Uint:
    case PixelFormat::D32Float: return {};
    case PixelFormat::R8Unorm: return { 1, MipSample::Unorm8, false, false };
    case PixelFormat::R8Srgb: return { 1, MipSample::Unorm8, false, true };
    case PixelFormat::Rg8Unorm: return { 2, MipSample::Unorm8, false, false };
    case PixelFormat::Rgb8Unorm: return { 3, MipSample::Unorm8, false, false };
    case PixelFormat::Rgb8Srgb: return { 3, MipSample::Unorm8, false, true };
    case PixelFormat::Rgba8Unorm: return { 4, MipSample::Unorm8, false, false };
    case PixelFormat::Rgba8Srgb: return { 4, MipSample::Unorm8, false, true };
    case PixelFormat::Bgra8Unorm: return { 4, MipSample::Unorm8, true, false };
    case PixelFormat::Bgra8Srgb: return { 4, MipSample::Unorm8, true, true };
    case PixelFormat::R16Float: return { 1, MipSample::HalfFloat, false, false };
    case PixelFormat::Rg16Float: return { 2, MipSample::HalfFloat, false, false };
    case PixelFormat::Rgba16Float: return { 4, MipSample::HalfFloat, false, false };
    case PixelFormat::R32Float: return { 1, MipSample::Float32, false, false };
    case PixelFormat::Rg32Float: return { 2, MipSample::Float32, false, false };
    case PixelFormat::Rgba32Float: return { 4, MipSample::Float32, false, false };
    }
    return {};
}

/** @brief Converts one sRGB-encoded channel in [0, 1] to linear light. */
float decodeSrgb(const float value) noexcept
{
    if (value <= 0.04045F) {
        return value / 12.92F;
    }
    return std::pow((value + 0.055F) / 1.055F, 2.4F);
}

/** @brief Converts one linear channel to the sRGB-encoded range [0, 1]. */
float encodeSrgb(const float value) noexcept
{
    const float clamped = std::clamp(value, 0.0F, 1.0F);
    if (clamped <= 0.0031308F) {
        return clamped * 12.92F;
    }
    return 1.055F * std::pow(clamped, 1.0F / 2.4F) - 0.055F;
}

/** @brief Converts an IEEE-754 half to float. */
float halfToFloat(const std::uint16_t half) noexcept
{
    const std::uint32_t sign     = (static_cast<std::uint32_t>(half) & 0x8000U) << 16U;
    const std::uint32_t exponent = (static_cast<std::uint32_t>(half) >> 10U) & 0x1FU;
    std::uint32_t       mantissa = static_cast<std::uint32_t>(half) & 0x03FFU;
    std::uint32_t       bits     = 0U;
    if (exponent == 0U) {
        if (mantissa == 0U) {
            bits = sign;
        }
        else {
            // A half subnormal has no implicit leading bit; normalize it into a float exponent.
            int half_exponent = -14;
            while ((mantissa & 0x0400U) == 0U) {
                mantissa <<= 1U;
                --half_exponent;
            }
            mantissa &= 0x03FFU;
            bits = sign | (static_cast<std::uint32_t>(half_exponent + 127) << 23U) | (mantissa << 13U);
        }
    }
    else if (exponent == 0x1FU) {
        bits = sign | 0x7F800000U | (mantissa << 13U);
    }
    else {
        bits = sign | ((exponent + 112U) << 23U) | (mantissa << 13U);
    }
    float out = 0.0F;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

/** @brief Converts a float to IEEE-754 half (round-to-nearest-even, enough for mip filtering). */
std::uint16_t floatToHalf(const float value) noexcept
{
    std::uint32_t bits = 0U;
    std::memcpy(&bits, &value, sizeof(bits));
    const std::uint32_t sign     = (bits & 0x80000000U) >> 16U;
    const std::uint32_t exponent = (bits >> 23U) & 0xFFU;
    const std::uint32_t mantissa = bits & 0x007FFFFFU;
    if (exponent == 0xFFU) {
        return static_cast<std::uint16_t>(sign | 0x7C00U | (mantissa != 0U ? 0x0200U : 0U));
    }
    const int half_exponent = static_cast<int>(exponent) - 127 + 15;
    if (half_exponent >= 0x1F) {
        return static_cast<std::uint16_t>(sign | 0x7C00U);
    }
    if (half_exponent <= 0) {
        if (half_exponent < -10) {
            return static_cast<std::uint16_t>(sign);
        }
        // Round the implicit-leading-bit mantissa into the half subnormal range.
        const std::uint32_t full_mantissa = mantissa | 0x00800000U;
        const unsigned      shift         = static_cast<unsigned>(14 - half_exponent);
        const std::uint32_t shifted       = full_mantissa >> shift;
        const std::uint32_t remainder     = full_mantissa & ((1U << shift) - 1U);
        const std::uint32_t halfway       = 1U << (shift - 1U);
        const std::uint32_t rounded       =
            shifted + ((remainder > halfway || (remainder == halfway && (shifted & 1U) != 0U)) ? 1U : 0U);
        return static_cast<std::uint16_t>(sign | rounded);
    }
    // Round to nearest even at the 10-bit half mantissa; a carry into the implicit leading bit increments the exponent (and can overflow to infinity).
    const std::uint32_t lsb     = (mantissa >> 13U) & 1U;
    std::uint32_t       rounded = mantissa + 0x0FFFU + lsb;
    int                 exp     = half_exponent;
    if ((rounded & 0x00800000U) != 0U) {
        rounded &= 0x007FFFFFU;
        ++exp;
        if (exp >= 0x1F) {
            return static_cast<std::uint16_t>(sign | 0x7C00U);
        }
    }
    return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exp) << 10U) | (rounded >> 13U));
}

/** @brief Maps a logical channel index to its stored byte order (BGRA swaps red and blue). */
[[nodiscard]] constexpr int storedChannel(const int channel, const bool bgra) noexcept
{
    if (!bgra || channel >= 3) {
        return channel;
    }
    return channel == 0 ? 2 : (channel == 1 ? 1 : 0);
}

/** @brief Reads one pixel into linear per-channel floats. */
void readPixel(const std::byte* pixel, const MipPixelLayout& layout, MipTexel& out) noexcept
{
    out[0] = out[1] = out[2] = out[3] = 0.0F;
    switch (layout.sample) {
    case MipSample::Float32:
        for (int channel = 0; channel < layout.channels; ++channel) {
            float value = 0.0F;
            std::memcpy(&value, pixel + channel * 4, sizeof(value));
            out[channel] = value;
        }
        return;
    case MipSample::HalfFloat:
        for (int channel = 0; channel < layout.channels; ++channel) {
            std::uint16_t value = 0U;
            std::memcpy(&value, pixel + channel * 2, sizeof(value));
            out[channel] = halfToFloat(value);
        }
        return;
    case MipSample::Unorm8: break;
    }
    for (int channel = 0; channel < layout.channels; ++channel) {
        out[channel] = static_cast<float>(std::to_integer<std::uint8_t>(pixel[storedChannel(channel, layout.bgra)])) / 255.0F;
        if (layout.srgb && channel < 3) {
            out[channel] = decodeSrgb(out[channel]);
        }
    }
}

/** @brief Writes one linear per-channel pixel in the destination format. */
void writePixel(const MipTexel& in, std::byte* pixel, const MipPixelLayout& layout) noexcept
{
    switch (layout.sample) {
    case MipSample::Float32:
        for (int channel = 0; channel < layout.channels; ++channel) {
            std::memcpy(pixel + channel * 4, &in[channel], sizeof(float));
        }
        return;
    case MipSample::HalfFloat:
        for (int channel = 0; channel < layout.channels; ++channel) {
            const std::uint16_t value = floatToHalf(in[channel]);
            std::memcpy(pixel + channel * 2, &value, sizeof(value));
        }
        return;
    case MipSample::Unorm8: break;
    }
    for (int channel = 0; channel < layout.channels; ++channel) {
        float value = in[channel];
        if (layout.srgb && channel < 3) {
            value = encodeSrgb(value);
        }
        const int clamped = std::clamp(static_cast<int>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F)), 0, 255);
        pixel[storedChannel(channel, layout.bgra)] = static_cast<std::byte>(clamped);
    }
}

} // namespace

intrusive_ptr<Image> generateMipChain(const Image& base, int mip_count)
{
    const PixelFormat   format = base.format();
    const MipPixelLayout layout = mipLayoutOf(format);
    if (layout.channels == 0) {
        throw std::invalid_argument("generateMipChain: only colour pixel formats can build a mip chain");
    }
    const int capacity = Image::mipCapacity(base.width(), base.height());
    const int levels   = (mip_count == 0) ? capacity : mip_count;
    if (levels < 1 || levels > capacity) {
        throw std::invalid_argument("generateMipChain: mip count must lie in [1, mipCapacity(width, height)]");
    }
    auto out = intrusive_ptr<Image>(new Image(base.width(), base.height(), format, levels));
    const std::span<const std::byte> source_base = base.mipData(0);
    const std::span<std::byte>       dest_base   = out->mipData(0);
    std::memcpy(dest_base.data(), source_base.data(), source_base.size());

    const std::size_t bytes = bytesPerPixel(format);
    for (int level = 1; level < levels; ++level) {
        const int source_width  = out->mipWidth(level - 1);
        const int source_height = out->mipHeight(level - 1);
        const int dest_width    = out->mipWidth(level);
        const int dest_height   = out->mipHeight(level);
        const std::span<const std::byte> source = out->mipData(level - 1);
        const std::span<std::byte>       dest   = out->mipData(level);
        for (int y = 0; y < dest_height; ++y) {
            const int y0 = y * source_height / dest_height;
            const int y1 = std::min(std::max(y0 + 1, (y + 1) * source_height / dest_height), source_height);
            for (int x = 0; x < dest_width; ++x) {
                const int x0 = x * source_width / dest_width;
                const int x1 = std::min(std::max(x0 + 1, (x + 1) * source_width / dest_width), source_width);
                MipTexel sum{};
                int      count = 0;
                for (int sy = y0; sy < y1; ++sy) {
                    for (int sx = x0; sx < x1; ++sx) {
                        MipTexel texel{};
                        readPixel(source.data() + (static_cast<std::size_t>(sy) * source_width + sx) * bytes, layout, texel);
                        for (int channel = 0; channel < layout.channels; ++channel) {
                            sum[channel] += texel[channel];
                        }
                        ++count;
                    }
                }
                for (int channel = 0; channel < layout.channels; ++channel) {
                    sum[channel] /= static_cast<float>(count);
                }
                writePixel(sum, dest.data() + (static_cast<std::size_t>(y) * dest_width + x) * bytes, layout);
            }
        }
    }
    return out;
}

VN_IMAGING_NS_END
