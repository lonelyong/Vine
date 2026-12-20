#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>

#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/imaging/Image.hpp>
#include <vine/imaging/PixelFormat.hpp>

using vn::sptr;
using vn::imaging::bytesPerPixel;
using vn::imaging::channelCount;
using vn::imaging::formatName;
using vn::imaging::generateMipChain;
using vn::imaging::Image;
using vn::imaging::isDepthFormat;
using vn::imaging::isSrgbFormat;
using vn::imaging::PixelFormat;

namespace
{

/**
 * @brief The facts the free functions must report for one real format.
 *
 * Held as a table so that adding a format to the enum forces a decision here rather than
 * leaving its accessors untested.
 */
struct FormatFact {
    PixelFormat format;
    int         channels;
    std::size_t bytes;
    bool        depth;
    bool        srgb;
    const char* name;
};

const FormatFact kFacts[] = {
    { PixelFormat::R8Unorm,        1, 1,  false, false, "R8Unorm"        },
    { PixelFormat::R8Srgb,         1, 1,  false, true,  "R8Srgb"         },
    { PixelFormat::Rg8Unorm,       2, 2,  false, false, "Rg8Unorm"       },
    { PixelFormat::Rgb8Unorm,      3, 3,  false, false, "Rgb8Unorm"      },
    { PixelFormat::Rgb8Srgb,       3, 3,  false, true,  "Rgb8Srgb"       },
    { PixelFormat::Rgba8Unorm,     4, 4,  false, false, "Rgba8Unorm"     },
    { PixelFormat::Rgba8Srgb,      4, 4,  false, true,  "Rgba8Srgb"      },
    { PixelFormat::Bgra8Unorm,     4, 4,  false, false, "Bgra8Unorm"     },
    { PixelFormat::Bgra8Srgb,      4, 4,  false, true,  "Bgra8Srgb"      },
    { PixelFormat::R16Float,       1, 2,  false, false, "R16Float"       },
    { PixelFormat::Rg16Float,      2, 4,  false, false, "Rg16Float"      },
    { PixelFormat::Rgba16Float,    4, 8,  false, false, "Rgba16Float"    },
    { PixelFormat::R32Float,       1, 4,  false, false, "R32Float"       },
    { PixelFormat::Rg32Float,      2, 8,  false, false, "Rg32Float"      },
    { PixelFormat::Rgba32Float,    4, 16, false, false, "Rgba32Float"    },
    { PixelFormat::D16Unorm,       1, 2,  true,  false, "D16Unorm"       },
    { PixelFormat::D24UnormS8Uint, 2, 4,  true,  false, "D24UnormS8Uint" },
    { PixelFormat::D32Float,       1, 4,  true,  false, "D32Float"       },
};

/// A value that cannot be any enumerator, used to probe the out-of-range path.
const PixelFormat kBogusFormat = static_cast<PixelFormat>(200);

} // namespace

TEST(PixelFormatTest, ReportsTheFactsOfEveryFormat)
{
    for (const FormatFact& fact : kFacts) {
        SCOPED_TRACE(fact.name);

        EXPECT_EQ(channelCount(fact.format), fact.channels);
        EXPECT_EQ(bytesPerPixel(fact.format), fact.bytes);
        EXPECT_EQ(isDepthFormat(fact.format), fact.depth);
        EXPECT_EQ(isSrgbFormat(fact.format), fact.srgb);
        EXPECT_STREQ(formatName(fact.format), fact.name);
    }
}

TEST(PixelFormatTest, UnknownIsNotAFormat)
{
    EXPECT_EQ(channelCount(PixelFormat::Unknown), 0);
    EXPECT_EQ(bytesPerPixel(PixelFormat::Unknown), 0);
    EXPECT_FALSE(isDepthFormat(PixelFormat::Unknown));
    EXPECT_FALSE(isSrgbFormat(PixelFormat::Unknown));
    EXPECT_STREQ(formatName(PixelFormat::Unknown), "Unknown");
}

TEST(PixelFormatTest, AnOutOfRangeValueReadsAsUnknown)
{
    EXPECT_EQ(channelCount(kBogusFormat), 0);
    EXPECT_EQ(bytesPerPixel(kBogusFormat), 0);
    EXPECT_FALSE(isDepthFormat(kBogusFormat));
    EXPECT_FALSE(isSrgbFormat(kBogusFormat));
    EXPECT_STREQ(formatName(kBogusFormat), "Unknown");
}

TEST(PixelFormatTest, EveryFormatHasItsOwnName)
{
    // A duplicated name would make a diagnostic point at the wrong format, and it is the kind
    // of mistake a copy-pasted table row causes.
    std::set<std::string> names;
    names.insert("Unknown");

    for (const FormatFact& fact : kFacts) {
        ASSERT_NE(formatName(fact.format), nullptr);
        EXPECT_TRUE(names.insert(formatName(fact.format)).second) << "duplicate name: " << fact.name;
    }
}

TEST(PixelFormatTest, NameIsAStableLiteral)
{
    // Documented as a static literal, so a caller may keep the pointer instead of copying it.
    EXPECT_EQ(formatName(PixelFormat::Rgba8Unorm), formatName(PixelFormat::Rgba8Unorm));
}

TEST(ImageMipCapacityTest, CountsLevelsDownToOnePixel)
{
    EXPECT_EQ(Image::mipCapacity(1, 1), 1);
    EXPECT_EQ(Image::mipCapacity(2, 2), 2);
    EXPECT_EQ(Image::mipCapacity(8, 8), 4);
    EXPECT_EQ(Image::mipCapacity(16, 8), 5);
    EXPECT_EQ(Image::mipCapacity(7, 3), 3);
    EXPECT_EQ(Image::mipCapacity(8, 2), 4);
}

TEST(ImageMipCapacityTest, RejectsANonPositiveExtent)
{
    EXPECT_EQ(Image::mipCapacity(0, 8), 0);
    EXPECT_EQ(Image::mipCapacity(8, 0), 0);
    EXPECT_EQ(Image::mipCapacity(-1, 8), 0);
    EXPECT_EQ(Image::mipCapacity(0, 0), 0);
}

TEST(ImageTest, SingleMipIsOnePackedGrid)
{
    Image image(4, 3, PixelFormat::Rgba8Unorm);

    EXPECT_EQ(image.width(), 4);
    EXPECT_EQ(image.height(), 3);
    EXPECT_EQ(image.format(), PixelFormat::Rgba8Unorm);
    EXPECT_EQ(image.mipCount(), 1);
    EXPECT_EQ(image.mipWidth(0), 4);
    EXPECT_EQ(image.mipHeight(0), 3);
    EXPECT_EQ(image.mipByteSize(0), std::size_t{ 48 });
    EXPECT_EQ(image.totalByteSize(), std::size_t{ 48 });
    EXPECT_EQ(image.mipData(0).size(), std::size_t{ 48 });
}

TEST(ImageTest, MipLevelsHalveAndStopAtOnePixel)
{
    Image image(8, 4, PixelFormat::Rgba8Unorm, Image::mipCapacity(8, 4));

    ASSERT_EQ(image.mipCount(), 4);

    EXPECT_EQ(image.mipWidth(0), 8);
    EXPECT_EQ(image.mipHeight(0), 4);
    EXPECT_EQ(image.mipWidth(1), 4);
    EXPECT_EQ(image.mipHeight(1), 2);
    EXPECT_EQ(image.mipWidth(2), 2);
    EXPECT_EQ(image.mipHeight(2), 1);
    EXPECT_EQ(image.mipWidth(3), 1);
    EXPECT_EQ(image.mipHeight(3), 1);

    EXPECT_EQ(image.mipByteSize(0), std::size_t{ 128 });
    EXPECT_EQ(image.mipByteSize(1), std::size_t{ 32 });
    EXPECT_EQ(image.mipByteSize(2), std::size_t{ 8 });
    EXPECT_EQ(image.mipByteSize(3), std::size_t{ 4 });
    EXPECT_EQ(image.totalByteSize(), std::size_t{ 172 });
}

TEST(ImageTest, ANarrowImageClampsItsWidthToOnePixel)
{
    // 1x8 halves vertically only: the width cannot halve past a single pixel, and the level
    // below it is still one pixel rather than nothing.
    Image image(1, 8, PixelFormat::R8Unorm, 4);

    EXPECT_EQ(image.mipWidth(0), 1);
    EXPECT_EQ(image.mipHeight(0), 8);
    EXPECT_EQ(image.mipWidth(3), 1);
    EXPECT_EQ(image.mipHeight(3), 1);
    EXPECT_EQ(image.mipByteSize(3), std::size_t{ 1 });
    EXPECT_EQ(image.totalByteSize(), std::size_t{ 15 });
}

TEST(ImageTest, NonSquareExtentsHalveIndependently)
{
    Image image(5, 3, PixelFormat::R8Unorm, 2);

    EXPECT_EQ(image.mipWidth(1), 2);
    EXPECT_EQ(image.mipHeight(1), 1);
    EXPECT_EQ(image.mipByteSize(0), std::size_t{ 15 });
    EXPECT_EQ(image.mipByteSize(1), std::size_t{ 2 });
    EXPECT_EQ(image.totalByteSize(), std::size_t{ 17 });
}

TEST(ImageTest, MipLevelsAreContiguousInsideOneAllocation)
{
    Image image(8, 4, PixelFormat::Rgba8Unorm, 4);

    const std::byte* base   = image.mipData(0).data();
    std::size_t      offset = 0;

    for (int mip = 0; mip < image.mipCount(); ++mip) {
        EXPECT_EQ(image.mipData(mip).data(), base + offset) << "mip " << mip;
        EXPECT_EQ(image.mipData(mip).size(), image.mipByteSize(mip)) << "mip " << mip;
        offset += image.mipByteSize(mip);
    }

    EXPECT_EQ(offset, image.totalByteSize());
}

TEST(ImageTest, EveryPixelStartsZeroed)
{
    Image image(3, 2, PixelFormat::R8Unorm, 2);

    const Image& view = image;
    for (int mip = 0; mip < view.mipCount(); ++mip) {
        for (std::byte value : view.mipData(mip)) {
            ASSERT_EQ(std::to_integer<unsigned>(value), 0u) << "mip " << mip;
        }
    }
}

TEST(ImageTest, WritingOneMipDoesNotTouchItsNeighbours)
{
    Image image(8, 4, PixelFormat::Rgba8Unorm, 4);

    std::span<std::byte> level = image.mipData(1);
    ASSERT_EQ(level.size(), std::size_t{ 32 });

    level[0]                = std::byte{ 0x5A };
    level[level.size() - 1] = std::byte{ 0x5A };

    const Image& view = image;
    EXPECT_EQ(std::to_integer<unsigned>(view.mipData(1)[0]), 0x5Au);
    EXPECT_EQ(std::to_integer<unsigned>(view.mipData(1)[level.size() - 1]), 0x5Au);

    for (int mip : { 0, 2, 3 }) {
        for (std::byte value : view.mipData(mip)) {
            ASSERT_EQ(std::to_integer<unsigned>(value), 0u) << "mip " << mip;
        }
    }
}

TEST(ImageTest, AMipIndexOutOfRangeClampsToTheLastLevel)
{
    Image image(8, 4, PixelFormat::Rgba8Unorm, 4);

    EXPECT_EQ(image.mipWidth(99), image.mipWidth(3));
    EXPECT_EQ(image.mipHeight(99), image.mipHeight(3));
    EXPECT_EQ(image.mipByteSize(99), image.mipByteSize(3));
    EXPECT_EQ(image.mipData(99).data(), image.mipData(3).data());

    // A negative index clamps to the base level rather than reading before the allocation.
    EXPECT_EQ(image.mipWidth(-5), image.mipWidth(0));
    EXPECT_EQ(image.mipData(-5).data(), image.mipData(0).data());
}

TEST(ImageTest, RejectsANonPositiveSize)
{
    EXPECT_THROW(Image(0, 4, PixelFormat::Rgba8Unorm), std::invalid_argument);
    EXPECT_THROW(Image(4, 0, PixelFormat::Rgba8Unorm), std::invalid_argument);
    EXPECT_THROW(Image(-1, 4, PixelFormat::Rgba8Unorm), std::invalid_argument);
    EXPECT_THROW(Image(4, -1, PixelFormat::Rgba8Unorm), std::invalid_argument);
}

TEST(ImageTest, RejectsAFormatWithoutAPixelSize)
{
    EXPECT_THROW(Image(4, 4, PixelFormat::Unknown), std::invalid_argument);
    EXPECT_THROW(Image(4, 4, kBogusFormat), std::invalid_argument);
}

TEST(ImageTest, RejectsAMipCountOutsideTheChainsCapacity)
{
    // 8x4 holds exactly 4 levels, so 0, a negative, and 5 are all rejected while 1 and 4 are not.
    EXPECT_THROW(Image(8, 4, PixelFormat::Rgba8Unorm, 0), std::invalid_argument);
    EXPECT_THROW(Image(8, 4, PixelFormat::Rgba8Unorm, -1), std::invalid_argument);
    EXPECT_THROW(Image(8, 4, PixelFormat::Rgba8Unorm, 5), std::invalid_argument);

    EXPECT_NO_THROW(Image(8, 4, PixelFormat::Rgba8Unorm, 1));
    EXPECT_NO_THROW(Image(8, 4, PixelFormat::Rgba8Unorm, 4));
}

TEST(ImageTest, GenerateMipChainAveragesLinearAndSrgbInTheRightSpace)
{
    // 2x2: black, red, green, white -> the linear average is (0.5, 0.5, 0.25, 1).
    Image base(2, 2, PixelFormat::Rgba8Unorm, 1);
    const auto colours = std::array<std::array<std::uint8_t, 4>, 4>{
        {
         { 0U, 0U, 0U, 255U },
         { 255U, 0U, 0U, 255U },
         { 0U, 255U, 0U, 255U },
         { 255U, 255U, 255U, 255U },
        }
    };
    for (std::size_t texel = 0; texel < colours.size(); ++texel) {
        for (std::size_t channel = 0; channel < 4U; ++channel) {
            base.mipData(0)[texel * 4U + channel] = static_cast<std::byte>(colours[texel][channel]);
        }
    }

    const sptr<Image> chain = generateMipChain(base);
    ASSERT_EQ(chain->mipCount(), 2);
    ASSERT_EQ(chain->mipData(0).size(), base.mipData(0).size());
    for (std::size_t byte = 0; byte < base.mipData(0).size(); ++byte) {
        EXPECT_EQ(chain->mipData(0)[byte], base.mipData(0)[byte]);
    }
    const auto level = chain->mipData(1);
    EXPECT_NEAR(std::to_integer<int>(level[0]), 128, 1);
    EXPECT_NEAR(std::to_integer<int>(level[1]), 128, 1);
    EXPECT_NEAR(std::to_integer<int>(level[2]), 64, 1);
    EXPECT_EQ(std::to_integer<int>(level[3]), 255);

    // Two black and two white texels in sRGB average to linear 0.5 -> 188 encoded, not 128.
    Image srgb(2, 2, PixelFormat::Rgba8Srgb, 1);
    for (std::size_t texel = 0; texel < 4U; ++texel) {
        const std::uint8_t value = texel < 2U ? 0U : 255U;
        srgb.mipData(0)[texel * 4U + 0U] = static_cast<std::byte>(value);
        srgb.mipData(0)[texel * 4U + 1U] = static_cast<std::byte>(value);
        srgb.mipData(0)[texel * 4U + 2U] = static_cast<std::byte>(value);
        srgb.mipData(0)[texel * 4U + 3U] = std::byte{ 255U };
    }
    const sptr<Image> srgb_chain = generateMipChain(srgb);
    ASSERT_EQ(srgb_chain->mipCount(), 2);
    EXPECT_NEAR(std::to_integer<int>(srgb_chain->mipData(1)[0]), 188, 1);
}

TEST(ImageTest, GenerateMipChainCoversOddFootprintsAndRefusesDepth)
{
    Image base(3, 1, PixelFormat::R8Unorm, 1);
    base.mipData(0)[0] = std::byte{ 0U };
    base.mipData(0)[1] = std::byte{ 128U };
    base.mipData(0)[2] = std::byte{ 255U };

    const sptr<Image> chain = generateMipChain(base, 2);
    ASSERT_EQ(chain->mipCount(), 2);
    EXPECT_EQ(chain->mipWidth(1), 1);
    EXPECT_NEAR(std::to_integer<int>(chain->mipData(1)[0]), 128, 1) << "the 3-wide footprint is covered whole";

    Image floats(2, 1, PixelFormat::R32Float, 1);
    float a = 1.0F;
    float b = 3.0F;
    std::memcpy(floats.mipData(0).data(), &a, sizeof(a));
    std::memcpy(floats.mipData(0).data() + sizeof(a), &b, sizeof(b));
    const sptr<Image> averaged = generateMipChain(floats);
    float result = 0.0F;
    std::memcpy(&result, averaged->mipData(1).data(), sizeof(result));
    EXPECT_FLOAT_EQ(result, 2.0F);

    EXPECT_THROW((void)generateMipChain(base, 3), std::invalid_argument);
    EXPECT_EQ(generateMipChain(base, 1)->mipCount(), 1);
    Image depth(2, 2, PixelFormat::D32Float, 1);
    EXPECT_THROW((void)generateMipChain(depth), std::invalid_argument);
}

TEST(ImageTest, GenerateMipChainRoundsHalfFloatsToNearestEven)
{
    const auto writeHalf = [](Image& image, const std::size_t texel, const std::uint16_t bits) {
        std::memcpy(image.mipData(0).data() + texel * 2U, &bits, sizeof(bits));
    };
    const auto readHalf = [](const Image& image, const int level) {
        std::uint16_t bits = 0U;
        std::memcpy(&bits, image.mipData(level).data(), sizeof(bits));
        return bits;
    };

    // 1.9990234375 (0x3FFF) and 2.0 (0x4000) average to the midpoint 1.99951171875, whose
    // half result is 2.0 by round-to-nearest-even: the carry out of the 10-bit mantissa
    // must increment the exponent instead of being truncated away.
    Image midpoint(2, 1, PixelFormat::R16Float, 1);
    writeHalf(midpoint, 0U, 0x3FFFU);
    writeHalf(midpoint, 1U, 0x4000U);
    EXPECT_EQ(readHalf(*generateMipChain(midpoint, 2), 1), 0x4000U);

    // A normal conversion keeps its mantissa: (1.0078125 + 1.0) / 2 = 1.00390625 has
    // half bits 0x3C04; checking a mantissa with bit 15 set catches a bogus exponent bump.
    Image normal(2, 1, PixelFormat::R16Float, 1);
    writeHalf(normal, 0U, 0x3C08U);
    writeHalf(normal, 1U, 0x3C00U);
    EXPECT_EQ(readHalf(*generateMipChain(normal, 2), 1), 0x3C04U);

    // The smallest half subnormal must survive the read-average-write round trip.
    Image subnormal(2, 1, PixelFormat::R16Float, 1);
    writeHalf(subnormal, 0U, 0x0001U);
    writeHalf(subnormal, 1U, 0x0001U);
    EXPECT_EQ(readHalf(*generateMipChain(subnormal, 2), 1), 0x0001U);
}

static_assert(!std::is_base_of_v<vn::Object, Image>,
              "Image is a shared plain class, not a vn::Object: nothing queries its runtime type");

TEST(ImageTest, IsSharedThroughSptr)
{
    sptr<Image> image = vn::make_shared<Image>(2, 2, PixelFormat::R8Unorm);

    EXPECT_EQ(image.useCount(), 1u);

    {
        sptr<Image> second(image);
        EXPECT_EQ(second.get(), image.get());
        EXPECT_EQ(image.useCount(), 2u);
    }

    EXPECT_EQ(image.useCount(), 1u);
}
