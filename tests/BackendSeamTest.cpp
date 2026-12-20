/**
 * @brief The SDK backend seam's device-free CONTRACT values, compiled into every test binary that links the seam.
 *
 * THE ENTRY CONDITION OF A BACKEND: implementing the seam means these cases pass against it. They carry no device,
 * so a backend - same family or not - can run them before it draws anything.
 *
 * What stays here is the SDK's own vocabulary whose bytes the host reads: the readback tables and the depth
 * decoder (`Readback.hpp`). The backend-owned mechanisms that once sat beside it - the frame gate, the device
 * clock and frame timeline, the retirement queue, the target plan, the pipeline-key audit table - moved into
 * `gfx_backend_vk/internal` with their unit cases in `tests/test_vk/BackendMechanismTest.cpp`
 * (ADR-2026-12-20-backend-mechanisms-belong-to-the-backend.md): they describe one backend's device state, so
 * the SDK keeps only the contract and the values a host reads.
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>

#include <vine/graphics/Readback.hpp>
#include <vine/graphics/RenderTarget.hpp>

using vn::graphics::RenderTarget;

TEST(CoreReadbackTest, TheTablesAnswerATexelWidthOrNothingAndCoverBothSides)
{
    using vn::graphics::colorBytesPerTexel;
    using vn::graphics::depthBytesPerTexel;

    // The colour half serves the 8-bit family, and a texel's width IS its channel count: one byte per channel, so a
    // coverage mask (R8) reads exactly like a colour (RGBA8) does, one or two bytes per texel.
    EXPECT_EQ(colorBytesPerTexel(RenderTarget::ColorFormat::RGBA8), std::optional<std::uint32_t>{ 4U });
    EXPECT_EQ(colorBytesPerTexel(RenderTarget::ColorFormat::RG8), std::optional<std::uint32_t>{ 2U });
    EXPECT_EQ(colorBytesPerTexel(RenderTarget::ColorFormat::R8), std::optional<std::uint32_t>{ 1U });

    // The float family has no packing: this table promises "copy the texels, no conversion", and a byte count alone
    // does not describe a half or a full float to a caller decoding bytes. One spelling for one fact - there is no
    // second `readable` flag that could disagree with the width.
    for (const RenderTarget::ColorFormat floated : { RenderTarget::ColorFormat::RGBA16F,
                                                     RenderTarget::ColorFormat::RGBA32F,
                                                     RenderTarget::ColorFormat::R16F,
                                                     RenderTarget::ColorFormat::RG16F,
                                                     RenderTarget::ColorFormat::R32F,
                                                     RenderTarget::ColorFormat::RG32F })
    {
        EXPECT_EQ(colorBytesPerTexel(floated), std::nullopt) << "a float colour attachment has no byte-per-channel packing";
    }

    // The depth half: D16 is two bytes (and gets scaled on decode), D32 / D32F four (raw float), and the combined
    // format answers nothing rather than letting its first bytes be read as a depth.
    EXPECT_EQ(depthBytesPerTexel(RenderTarget::DepthFormat::D16), std::optional<std::uint32_t>{ 2U });
    EXPECT_EQ(depthBytesPerTexel(RenderTarget::DepthFormat::D32), std::optional<std::uint32_t>{ 4U });
    EXPECT_EQ(depthBytesPerTexel(RenderTarget::DepthFormat::D32F), std::optional<std::uint32_t>{ 4U });
    EXPECT_EQ(depthBytesPerTexel(RenderTarget::DepthFormat::D24), std::nullopt);
}

TEST(CoreReadbackTest, TheDepthDecodeIsTheFormatsOwnConversion)
{
    using vn::graphics::decodeDepth;

    // D32 / D32F: the stored bits are the value.
    {
        const std::array<float, 3> values{ 0.0F, 0.5F, 1.25F };
        const auto                 bytes   = std::as_bytes(std::span(values));
        const auto                 decoded = decodeDepth(RenderTarget::DepthFormat::D32, bytes);
        ASSERT_EQ(decoded.size(), 3U);
        EXPECT_FLOAT_EQ(decoded[0], 0.0F);
        EXPECT_FLOAT_EQ(decoded[1], 0.5F);
        EXPECT_FLOAT_EQ(decoded[2], 1.25F) << "raw, not clamped: the attachment's own numbers";
    }

    // D16_UNORM: the stored integer divided by its full scale (65535) - the conversion the format defines.
    {
        const std::array<std::uint16_t, 4> stored{ 0U, 32768U, 65535U, 1U };
        const auto                         bytes   = std::as_bytes(std::span(stored));
        const auto                         decoded = decodeDepth(RenderTarget::DepthFormat::D16, bytes);
        ASSERT_EQ(decoded.size(), 4U);
        EXPECT_FLOAT_EQ(decoded[0], 0.0F);
        EXPECT_NEAR(decoded[1], 0.5000076F, 1.0e-6F) << "0.5 is not exactly representable in 16 bits, and the "
                                                        "decode must not pretend otherwise";
        EXPECT_FLOAT_EQ(decoded[2], 1.0F);
        EXPECT_NEAR(decoded[3], 1.0F / 65535.0F, 1.0e-9F);
    }

    // A format that cannot be read, and a buffer that is not a whole number of texels: no probe at all rather
    // than a plausible-looking half image.
    {
        const std::array<std::byte, 4> bytes{};
        EXPECT_TRUE(decodeDepth(RenderTarget::DepthFormat::D24, bytes).empty());
        const std::array<std::byte, 3> odd{};
        EXPECT_TRUE(decodeDepth(RenderTarget::DepthFormat::D16, odd).empty())
            << "half a texel is not a value: a probe built from it would claim a region is empty";
        EXPECT_TRUE(decodeDepth(RenderTarget::DepthFormat::D32, odd).empty());
    }
}
