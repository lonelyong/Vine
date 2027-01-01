#include "GameAssets.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/imaging/Image.hpp>
#include <vine/imaging/PixelFormat.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/Sampler.hpp>
#include <vine/graphics/Texture.hpp>

#include "SkyMap.hpp"

namespace gamedemo
{

namespace
{

constexpr double kTwoPi = 6.28318530717958647692;
constexpr float  kPiF = 3.14159265358979323846f;

/**
 * @brief One procedural surface sample: encoded colour, height for normal derivation, and PBR scalars.
 */
struct SurfaceSample
{
    std::uint8_t r{};
    std::uint8_t g{};
    std::uint8_t b{};
    std::uint8_t a{ 255 };
    float        height{ 0.5f };
    float        roughness{ 0.8f };
    float        metallic{ 0.0f };
};

/**
 * @brief Three maps of one procedural surface.
 */
struct SurfaceMaps
{
    vn::sptr<vn::graphics::Texture2D> base;
    vn::sptr<vn::graphics::Texture2D> metallic_roughness;
    vn::sptr<vn::graphics::Texture2D> normal;
};

/**
 * @brief Converts one component in [0, 1] to an 8-bit texel byte.
 *
 * @param value Component value, clamped into [0, 1].
 * @return The rounded byte.
 */
std::uint8_t toByte(float value) noexcept
{
    return static_cast<std::uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

/**
 * @brief Encodes one linear colour component as sRGB.
 *
 * @param linear Linear-light component, clamped to [0, 1].
 * @return The sRGB-encoded component.
 */
float srgbEncode(float linear) noexcept
{
    const float c = std::clamp(linear, 0.0f, 1.0f);
    if (c <= 0.0031308f) {
        return 12.92f * c;
    }
    return 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

/**
 * @brief Deterministic 2D integer hash in [0, 1).
 *
 * @param x    Cell X.
 * @param y    Cell Y.
 * @param seed Pattern seed.
 * @return Hash value in [0, 1).
 */
float hashCell(int x, int y, std::uint32_t seed) noexcept
{
    std::uint32_t h = static_cast<std::uint32_t>(x) * 0x9E3779B1u ^ static_cast<std::uint32_t>(y) * 0x85EBCA77u ^ seed * 0xC2B2AE3Du;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return static_cast<float>(h & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

/**
 * @brief Wraps an integer into [0, period).
 *
 * @param value  Integer to wrap.
 * @param period Positive period.
 * @return Wrapped non-negative index.
 */
int wrapIndex(int value, int period) noexcept
{
    const int remainder = value % period;
    return remainder < 0 ? remainder + period : remainder;
}

/**
 * @brief Periodic value noise on a [0, 1] x [0, 1] square.
 *
 * @param u        Horizontal coordinate in [0, 1].
 * @param v        Vertical coordinate in [0, 1].
 * @param period_x Lattice cells across U.
 * @param period_y Lattice cells across V.
 * @param seed     Pattern seed.
 * @return Noise value in [0, 1].
 */
float valueNoise(float u, float v, int period_x, int period_y, std::uint32_t seed) noexcept
{
    const float x = u * static_cast<float>(period_x);
    const float y = v * static_cast<float>(period_y);
    const int   x0 = static_cast<int>(std::floor(x));
    const int   y0 = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(x0);
    const float fy = y - static_cast<float>(y0);
    const float sx = fx * fx * (3.0f - 2.0f * fx);
    const float sy = fy * fy * (3.0f - 2.0f * fy);
    const int   xa = wrapIndex(x0, period_x);
    const int   xb = wrapIndex(x0 + 1, period_x);
    const int   ya = wrapIndex(y0, period_y);
    const int   yb = wrapIndex(y0 + 1, period_y);
    const float n00 = hashCell(xa, ya, seed);
    const float n10 = hashCell(xb, ya, seed);
    const float n01 = hashCell(xa, yb, seed);
    const float n11 = hashCell(xb, yb, seed);
    const float nx0 = n00 + (n10 - n00) * sx;
    const float nx1 = n01 + (n11 - n01) * sx;
    return nx0 + (nx1 - nx0) * sy;
}

/**
 * @brief Periodic fractal value noise in [0, 1].
 *
 * @param u        Horizontal coordinate in [0, 1].
 * @param v        Vertical coordinate in [0, 1].
 * @param period_x Base lattice cells across U.
 * @param period_y Base lattice cells across V.
 * @param seed     Pattern seed.
 * @param octaves  Number of summed octaves.
 * @return Noise value in [0, 1].
 */
float fbm(float u, float v, int period_x, int period_y, std::uint32_t seed, int octaves = 4) noexcept
{
    float sum = 0.0f;
    float amplitude = 0.5f;
    float total = 0.0f;
    for (int octave = 0; octave < octaves; ++octave) {
        sum += amplitude * valueNoise(u, v, period_x << octave, period_y << octave, seed + static_cast<std::uint32_t>(octave) * 7919u);
        total += amplitude;
        amplitude *= 0.5f;
    }
    return total > 0.0f ? sum / total : 0.0f;
}

/**
 * @brief Deterministic 3D integer hash in [0, 1).
 *
 * @param x    Cell X.
 * @param y    Cell Y.
 * @param z    Cell Z.
 * @param seed Pattern seed.
 * @return Hash value in [0, 1).
 */
float hashCell3(int x, int y, int z, std::uint32_t seed) noexcept
{
    std::uint32_t h = static_cast<std::uint32_t>(x) * 0x9E3779B1u ^ static_cast<std::uint32_t>(y) * 0x85EBCA77u ^
                      static_cast<std::uint32_t>(z) * 0xC2B2AE3Du ^ seed * 0x27D4EB2Fu;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return static_cast<float>(h & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

/**
 * @brief Linear blend of two scalar values.
 *
 * @param a Lower value.
 * @param b Upper value.
 * @param t Blend factor in [0, 1].
 * @return Interpolated value.
 */
float mix(float a, float b, float t) noexcept
{
    return a + (b - a) * t;
}

/**
 * @brief Smooth Hermite interpolation between two edges.
 *
 * @param edge0 Value where the result is 0.
 * @param edge1 Value where the result is 1.
 * @param x     Input value.
 * @return Eased blend factor in [0, 1].
 */
float smoothStep(float edge0, float edge1, float x) noexcept
{
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/**
 * @brief Trilinear value noise on an unbounded 3D lattice.
 *
 * @param point Sample position in lattice cells.
 * @param seed  Pattern seed.
 * @return Noise value in [0, 1].
 */
float valueNoise3(const vn::math::Vec3f& point, std::uint32_t seed) noexcept
{
    const int   x0 = static_cast<int>(std::floor(point.x));
    const int   y0 = static_cast<int>(std::floor(point.y));
    const int   z0 = static_cast<int>(std::floor(point.z));
    const float fx = point.x - static_cast<float>(x0);
    const float fy = point.y - static_cast<float>(y0);
    const float fz = point.z - static_cast<float>(z0);
    const float sx = fx * fx * (3.0f - 2.0f * fx);
    const float sy = fy * fy * (3.0f - 2.0f * fy);
    const float sz = fz * fz * (3.0f - 2.0f * fz);
    const int   x1 = x0 + 1;
    const int   y1 = y0 + 1;
    const int   z1 = z0 + 1;
    const float nx00 = mix(hashCell3(x0, y0, z0, seed), hashCell3(x1, y0, z0, seed), sx);
    const float nx10 = mix(hashCell3(x0, y1, z0, seed), hashCell3(x1, y1, z0, seed), sx);
    const float nx01 = mix(hashCell3(x0, y0, z1, seed), hashCell3(x1, y0, z1, seed), sx);
    const float nx11 = mix(hashCell3(x0, y1, z1, seed), hashCell3(x1, y1, z1, seed), sx);
    const float ny0  = mix(nx00, nx10, sy);
    const float ny1  = mix(nx01, nx11, sy);
    return mix(ny0, ny1, sz);
}

/**
 * @brief Fractal value noise over a 3D direction field.
 *
 * @param point   Sample position in lattice cells.
 * @param seed    Pattern seed.
 * @param octaves Number of summed octaves.
 * @return Noise value in [0, 1].
 */
float fbm3(const vn::math::Vec3f& point, std::uint32_t seed, int octaves = 4) noexcept
{
    float       sum       = 0.0f;
    float       amplitude = 0.5f;
    float       total     = 0.0f;
    std::size_t scale     = 1u;
    for (int octave = 0; octave < octaves; ++octave) {
        const vn::math::Vec3f scaled{ point.x * static_cast<float>(scale), point.y * static_cast<float>(scale), point.z * static_cast<float>(scale) };
        sum += amplitude * valueNoise3(scaled, seed + static_cast<std::uint32_t>(octave) * 7919u);
        total += amplitude;
        amplitude *= 0.5f;
        scale <<= 1u;
    }
    return total > 0.0f ? sum / total : 0.0f;
}

/**
 * @brief Creates a Texture2D from a base image, generating a full mip chain.
 *
 * @param base Image at mip level 0; ownership is kept through the generated chain.
 * @return The texture, or null when @p base is null.
 */
vn::sptr<vn::graphics::Texture2D> textureFromImage(const vn::sptr<vn::imaging::Image>& base)
{
    if (base == nullptr) {
        return {};
    }
    const auto chain    = vn::imaging::generateMipChain(*base, 0);
    auto       texture  = vn::make_shared<vn::graphics::Texture2D>(base->width(), base->height(), base->format(), chain->mipCount());
    texture->setImage(chain);
    return texture;
}

/**
 * @brief Builds the base-colour, metallic-roughness and normal maps of one procedural surface.
 *
 * @param size      Square texture edge in texels.
 * @param normal_strength Height-gradient scale for the normal map.
 * @param sampler   Surface sample function taking (u, v) in [0, 1].
 * @return The three maps.
 */
template <typename SamplerFn>
SurfaceMaps buildSurfaceMaps(int size, float normal_strength, const SamplerFn& sampler)
{
    std::vector<SurfaceSample> samples(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
            samples[static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)] = sampler(u, v);
        }
    }

    auto base_image = vn::make_shared<vn::imaging::Image>(size, size, vn::imaging::PixelFormat::Rgba8Srgb, 1);
    auto mr_image   = vn::make_shared<vn::imaging::Image>(size, size, vn::imaging::PixelFormat::Rgba8Unorm, 1);
    auto nr_image   = vn::make_shared<vn::imaging::Image>(size, size, vn::imaging::PixelFormat::Rgba8Unorm, 1);
    auto base_px    = base_image->mipData(0);
    auto mr_px      = mr_image->mipData(0);
    auto nr_px      = nr_image->mipData(0);

    const auto at = [&](int x, int y) -> const SurfaceSample& {
        const int wx = wrapIndex(x, size);
        const int wy = wrapIndex(y, size);
        return samples[static_cast<std::size_t>(wy) * static_cast<std::size_t>(size) + static_cast<std::size_t>(wx)];
    };

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const SurfaceSample& sample = at(x, y);
            const std::size_t    offset = (static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4u;
            base_px[offset + 0u] = static_cast<std::byte>(sample.r);
            base_px[offset + 1u] = static_cast<std::byte>(sample.g);
            base_px[offset + 2u] = static_cast<std::byte>(sample.b);
            base_px[offset + 3u] = static_cast<std::byte>(sample.a);
            mr_px[offset + 0u]   = static_cast<std::byte>(255);
            mr_px[offset + 1u]   = static_cast<std::byte>(toByte(sample.roughness));
            mr_px[offset + 2u]   = static_cast<std::byte>(toByte(sample.metallic));
            mr_px[offset + 3u]   = static_cast<std::byte>(255);

            const float dx = (at(x + 1, y).height - at(x - 1, y).height) * normal_strength;
            const float dy = (at(x, y + 1).height - at(x, y - 1).height) * normal_strength;
            float       nx = -dx;
            float       ny = -dy;
            float       nz = 1.0f;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (len > 0.0f) {
                nx /= len;
                ny /= len;
                nz /= len;
            }
            nr_px[offset + 0u] = static_cast<std::byte>(toByte(nx * 0.5f + 0.5f));
            nr_px[offset + 1u] = static_cast<std::byte>(toByte(ny * 0.5f + 0.5f));
            nr_px[offset + 2u] = static_cast<std::byte>(toByte(nz * 0.5f + 0.5f));
            nr_px[offset + 3u] = static_cast<std::byte>(255);
        }
    }

    return { textureFromImage(base_image), textureFromImage(mr_image), textureFromImage(nr_image) };
}

/**
 * @brief Samples the staggered stone-paver pattern used by the ground, paths and plaza.
 *
 * @param seed Pattern seed.
 * @param u    U coordinate in [0, 1].
 * @param v    V coordinate in [0, 1].
 * @return Surface sample.
 */
SurfaceSample samplePavers(std::uint32_t seed, float u, float v) noexcept
{
    constexpr int cols = 4;
    constexpr int rows = 4;
    const float   fy = v * static_cast<float>(rows);
    const int     row = static_cast<int>(std::floor(fy));
    const float   ly = fy - static_cast<float>(row);
    const float   fx = u * static_cast<float>(cols) + ((row & 1) != 0 ? 0.5f : 0.0f);
    const int     col = static_cast<int>(std::floor(fx));
    const float   lx = fx - static_cast<float>(col);
    const int     col_wrapped = wrapIndex(col, cols);
    const int     row_wrapped = wrapIndex(row, rows);
    const float   edge = 0.04f;
    const bool    joint = lx < edge || lx > 1.0f - edge || ly < edge || ly > 1.0f - edge;
    const float   cell = hashCell(col_wrapped, row_wrapped, seed);
    const float   grain = fbm(u, v, 12, 12, seed ^ 0xA53Cu, 3);
    const float   base = joint ? 0.12f : mix(0.32f, 0.48f, cell);
    const float   tint = (grain - 0.5f) * 0.10f;
    const float   warm = joint ? 0.0f : mix(0.01f, 0.06f, cell);
    SurfaceSample sample;
    sample.r = toByte(base + tint + warm);
    sample.g = toByte(base + tint + warm * 0.4f);
    sample.b = toByte(base + tint - warm * 0.3f + 0.02f);
    sample.height = joint ? 0.10f : 0.78f + grain * 0.16f;
    sample.roughness = joint ? 0.95f : 0.70f + 0.18f * cell;
    sample.metallic = 0.0f;
    return sample;
}

/**
 * @brief Samples a square stone-floor tile pattern.
 *
 * @param seed Pattern seed.
 * @param u    U coordinate in [0, 1].
 * @param v    V coordinate in [0, 1].
 * @return Surface sample.
 */
SurfaceSample sampleTiles(std::uint32_t seed, float u, float v) noexcept
{
    constexpr int cols = 4;
    constexpr int rows = 4;
    const float   fx = u * static_cast<float>(cols);
    const float   fy = v * static_cast<float>(rows);
    const int     col = wrapIndex(static_cast<int>(std::floor(fx)), cols);
    const int     row = wrapIndex(static_cast<int>(std::floor(fy)), rows);
    const float   lx = fx - static_cast<float>(std::floor(fx));
    const float   ly = fy - static_cast<float>(std::floor(fy));
    const float   edge = 0.025f;
    const bool    joint = lx < edge || lx > 1.0f - edge || ly < edge || ly > 1.0f - edge;
    const float   cell = hashCell(col, row, seed);
    const float   vein = fbm(u, v, 6, 6, seed ^ 0x1F3Du, 4);
    const float   shade = joint ? 0.18f : mix(0.48f, 0.62f, cell) + (vein - 0.5f) * 0.10f;
    SurfaceSample sample;
    sample.r = toByte(shade + 0.035f);
    sample.g = toByte(shade + 0.025f);
    sample.b = toByte(shade - 0.01f);
    sample.height = joint ? 0.12f : 0.85f + vein * 0.08f;
    sample.roughness = joint ? 0.92f : 0.42f + 0.22f * cell;
    sample.metallic = 0.0f;
    return sample;
}

/**
 * @brief Samples the staggered brick pattern of exterior walls.
 *
 * @param seed Pattern seed.
 * @param u    U coordinate in [0, 1].
 * @param v    V coordinate in [0, 1].
 * @return Surface sample.
 */
SurfaceSample sampleBrick(std::uint32_t seed, float u, float v) noexcept
{
    constexpr int cols = 4;
    constexpr int rows = 8;
    const float   fy = v * static_cast<float>(rows);
    const int     row = static_cast<int>(std::floor(fy));
    const float   ly = fy - static_cast<float>(row);
    const float   fx = u * static_cast<float>(cols) + ((row & 1) != 0 ? 0.5f : 0.0f);
    const int     col = wrapIndex(static_cast<int>(std::floor(fx)), cols);
    const float   lx = fx - static_cast<float>(std::floor(fx));
    const float   edge = 0.045f;
    const bool    joint = lx < edge || lx > 1.0f - edge || ly < 0.10f || ly > 0.90f;
    const float   cell = hashCell(col, wrapIndex(row, rows), seed);
    const float   grain = fbm(u, v, 10, 10, seed ^ 0x77AAu, 3);
    SurfaceSample sample;
    if (joint) {
        const float mortar = 0.42f + (grain - 0.5f) * 0.08f;
        sample.r = toByte(mortar);
        sample.g = toByte(mortar * 0.97f);
        sample.b = toByte(mortar * 0.92f);
        sample.height = 0.12f;
        sample.roughness = 0.94f;
    }
    else {
        const float tone = mix(0.34f, 0.52f, cell);
        sample.r = toByte(tone + 0.13f + (grain - 0.5f) * 0.07f);
        sample.g = toByte(tone * 0.62f + (grain - 0.5f) * 0.05f);
        sample.b = toByte(tone * 0.45f + (grain - 0.5f) * 0.04f);
        sample.height = 0.80f + (grain - 0.5f) * 0.18f;
        sample.roughness = 0.80f + 0.12f * cell;
    }
    sample.metallic = 0.0f;
    return sample;
}

/**
 * @brief Samples the timber-plank pattern used by floors, stairs and furniture.
 *
 * @param seed Pattern seed.
 * @param u    U coordinate in [0, 1].
 * @param v    V coordinate in [0, 1].
 * @return Surface sample.
 */
SurfaceSample sampleWood(std::uint32_t seed, float u, float v) noexcept
{
    constexpr int planks = 4;
    const float   pv = v * static_cast<float>(planks);
    const int     plank = wrapIndex(static_cast<int>(std::floor(pv)), planks);
    const float   lv = pv - std::floor(pv);
    const float   grain = fbm(u, v, 3, 16, seed + static_cast<std::uint32_t>(plank) * 131u, 4);
    const float   fine = fbm(u, v, 8, 32, seed ^ 0x9911u, 3);
    const bool    seam = lv < 0.035f || lv > 0.965f || u < 0.012f || u > 0.988f;
    const float   tone = mix(0.30f, 0.46f, hashCell(plank, 3, seed));
    SurfaceSample sample;
    if (seam) {
        sample.r = toByte(0.15f);
        sample.g = toByte(0.10f);
        sample.b = toByte(0.06f);
        sample.height = 0.15f;
    }
    else {
        const float streak = (grain - 0.5f) * 0.18f + (fine - 0.5f) * 0.05f;
        sample.r = toByte(tone + 0.17f + streak);
        sample.g = toByte(tone * 0.68f + streak * 0.7f);
        sample.b = toByte(tone * 0.40f + streak * 0.4f);
        sample.height = 0.72f + grain * 0.12f;
    }
    sample.roughness = seam ? 0.9f : 0.55f + 0.18f * fine;
    sample.metallic = 0.0f;
    return sample;
}

/**
 * @brief Samples the veined stone pattern of columns and the monument.
 *
 * @param seed Pattern seed.
 * @param u    U coordinate in [0, 1].
 * @param v    V coordinate in [0, 1].
 * @return Surface sample.
 */
SurfaceSample sampleStone(std::uint32_t seed, float u, float v) noexcept
{
    const float vein = fbm(u, v, 4, 4, seed, 4);
    const float detail = fbm(u, v, 16, 16, seed ^ 0x4C4Cu, 3);
    const float ridge = 1.0f - std::abs(vein * 2.0f - 1.0f);
    const float tone = 0.55f + (detail - 0.5f) * 0.10f - std::pow(ridge, 6.0f) * 0.18f;
    SurfaceSample sample;
    sample.r = toByte(tone + 0.03f);
    sample.g = toByte(tone + 0.015f);
    sample.b = toByte(tone - 0.02f);
    sample.height = 0.5f + (detail - 0.5f) * 0.18f;
    sample.roughness = 0.42f + 0.18f * ridge + 0.12f * detail;
    sample.metallic = 0.0f;
    return sample;
}

/**
 * @brief Samples the plaster surface of interior partitions.
 *
 * @param seed Pattern seed.
 * @param u    U coordinate in [0, 1].
 * @param v    V coordinate in [0, 1].
 * @return Surface sample.
 */
SurfaceSample samplePlaster(std::uint32_t seed, float u, float v) noexcept
{
    const float noise = fbm(u, v, 6, 6, seed, 4);
    const float tone = 0.66f + (noise - 0.5f) * 0.08f;
    SurfaceSample sample;
    sample.r = toByte(tone + 0.06f);
    sample.g = toByte(tone + 0.035f);
    sample.b = toByte(tone - 0.01f);
    sample.height = 0.5f + (noise - 0.5f) * 0.10f;
    sample.roughness = 0.82f + (noise - 0.5f) * 0.08f;
    return sample;
}

/**
 * @brief Samples the slate roof shingle pattern.
 *
 * @param seed Pattern seed.
 * @param u    U coordinate in [0, 1].
 * @param v    V coordinate in [0, 1].
 * @return Surface sample.
 */
SurfaceSample sampleSlate(std::uint32_t seed, float u, float v) noexcept
{
    constexpr int cols = 4;
    constexpr int rows = 6;
    const float   fy = v * static_cast<float>(rows);
    const int     row = static_cast<int>(std::floor(fy));
    const float   ly = fy - static_cast<float>(row);
    const float   fx = u * static_cast<float>(cols) + ((row & 1) != 0 ? 0.5f : 0.0f);
    const float   lx = fx - std::floor(fx);
    const int     col = wrapIndex(static_cast<int>(std::floor(fx)), cols);
    const bool    seam = lx < 0.04f || lx > 0.96f || ly < 0.08f;
    const float   cell = hashCell(col, wrapIndex(row, rows), seed);
    const float   grain = fbm(u, v, 8, 8, seed ^ 0x3355u, 3);
    const float   tone = seam ? 0.10f : mix(0.15f, 0.24f, cell) + (grain - 0.5f) * 0.04f;
    SurfaceSample sample;
    sample.r = toByte(tone * 0.78f);
    sample.g = toByte(tone * 0.90f);
    sample.b = toByte(tone * 1.12f + 0.02f);
    sample.height = seam ? 0.2f : 0.72f + grain * 0.1f;
    sample.roughness = 0.62f + 0.20f * grain;
    return sample;
}

/**
 * @brief Samples the bark pattern of tree trunks.
 *
 * @param seed Pattern seed.
 * @param u    U coordinate around the trunk.
 * @param v    V coordinate along the trunk.
 * @return Surface sample.
 */
SurfaceSample sampleBark(std::uint32_t seed, float u, float v) noexcept
{
    const float furrow = fbm(u, v, 18, 2, seed, 4);
    const float ridge = std::pow(std::abs(furrow * 2.0f - 1.0f), 0.6f);
    const float tone = mix(0.16f, 0.34f, ridge);
    SurfaceSample sample;
    sample.r = toByte(tone + 0.07f);
    sample.g = toByte(tone * 0.72f + 0.01f);
    sample.b = toByte(tone * 0.48f);
    sample.height = ridge;
    sample.roughness = 0.88f + 0.1f * furrow;
    return sample;
}

/**
 * @brief Samples the mottled foliage pattern of tree canopies.
 *
 * @param seed Pattern seed.
 * @param u    U coordinate.
 * @param v    V coordinate.
 * @return Surface sample.
 */
SurfaceSample sampleFoliage(std::uint32_t seed, float u, float v) noexcept
{
    const float leaf = fbm(u, v, 10, 10, seed, 4);
    const float cluster = fbm(u, v, 3, 3, seed ^ 0x5A5Au, 3);
    const float tone = mix(0.30f, 0.62f, leaf * 0.65f + cluster * 0.35f);
    SurfaceSample sample;
    sample.r = toByte(tone * 0.42f);
    sample.g = toByte(tone * 0.86f);
    sample.b = toByte(tone * 0.36f);
    sample.height = leaf;
    sample.roughness = 0.90f;
    return sample;
}

/**
 * @brief Builds the base-colour and emissive facade maps of one building material variant.
 *
 * @param size       Square texture edge in texels.
 * @param seed       Pattern seed.
 * @param wall_r     Wall base red (display space).
 * @param wall_g     Wall base green.
 * @param wall_b     Wall base blue.
 * @param trim_r     Window-frame red.
 * @param trim_g     Window-frame green.
 * @param trim_b     Window-frame blue.
 * @param lit_fraction Fraction of windows whose interior light is on.
 * @return Pair of base-colour and emissive 2D textures.
 */
std::pair<vn::sptr<vn::graphics::Texture2D>, vn::sptr<vn::graphics::Texture2D>> buildFacadeMaps(int size, std::uint32_t seed, float wall_r, float wall_g,
                                                                                                   float wall_b, float trim_r, float trim_g,
                                                                                                   float trim_b, float lit_fraction)
{
    auto base_image = vn::make_shared<vn::imaging::Image>(size, size, vn::imaging::PixelFormat::Rgba8Srgb, 1);
    auto emis_image = vn::make_shared<vn::imaging::Image>(size, size, vn::imaging::PixelFormat::Rgba8Srgb, 1);
    auto base_px    = base_image->mipData(0);
    auto emis_px    = emis_image->mipData(0);

    constexpr int bays = 2;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
            const float bu = u * static_cast<float>(bays);
            const float bv = v * static_cast<float>(bays);
            const int   bay_x = wrapIndex(static_cast<int>(std::floor(bu)), bays);
            const int   bay_y = wrapIndex(static_cast<int>(std::floor(bv)), bays);
            const float lu = bu - std::floor(bu);
            const float lv = bv - std::floor(bv);

            // Stone courses behind the windows.
            const float wall_noise = fbm(u, v, 12, 12, seed, 3);
            const float course = std::floor(v * 32.0f);
            const float course_line = (v * 32.0f - course) < 0.12f ? 0.86f : 1.0f;
            float       r = wall_r * course_line + (wall_noise - 0.5f) * 0.06f;
            float       g = wall_g * course_line + (wall_noise - 0.5f) * 0.06f;
            float       b = wall_b * course_line + (wall_noise - 0.5f) * 0.06f;

            // Window opening and frame in the middle of each bay.
            const bool in_frame = lu > 0.16f && lu < 0.84f && lv > 0.14f && lv < 0.88f;
            const bool in_glass = lu > 0.21f && lu < 0.79f && lv > 0.19f && lv < 0.83f;
            const bool mullion = std::abs(lu - 0.50f) < 0.022f || std::abs(lv - 0.50f) < 0.026f;
            const bool sill = lv >= 0.88f && lv < 0.93f && lu > 0.12f && lu < 0.88f;

            float er = 0.0f, eg = 0.0f, eb = 0.0f;
            if (in_glass && !mullion) {
                const float depth_grad = mix(0.10f, 0.24f, lv - 0.19f);
                r = depth_grad * 0.65f;
                g = depth_grad * 0.82f;
                b = depth_grad * 1.05f;
                const float bay_rand = hashCell(bay_x, bay_y, seed ^ 0x9E37u);
                if (bay_rand < lit_fraction) {
                    const bool cool = hashCell(bay_x, bay_y, seed ^ 0x4D21u) > 0.72f;
                    const float glow = 0.62f + 0.38f * hashCell(bay_x, bay_y, seed ^ 0x1177u);
                    const float curtain = 0.78f + 0.22f * std::sin(lu * 46.0f + static_cast<float>(bay_x) * 2.0f) * 0.5f;
                    if (cool) {
                        er = 0.72f * glow * curtain;
                        eg = 0.82f * glow * curtain;
                        eb = 0.95f * glow * curtain;
                    }
                    else {
                        er = 1.00f * glow * curtain;
                        eg = 0.74f * glow * curtain;
                        eb = 0.42f * glow * curtain;
                    }
                }
            }
            else if (in_frame || sill) {
                const float trim_shade = 0.85f + 0.15f * ((lu + lv) * 0.5f);
                r = trim_r * trim_shade;
                g = trim_g * trim_shade;
                b = trim_b * trim_shade;
            }

            const std::size_t offset = (static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4u;
            base_px[offset + 0u] = static_cast<std::byte>(toByte(r));
            base_px[offset + 1u] = static_cast<std::byte>(toByte(g));
            base_px[offset + 2u] = static_cast<std::byte>(toByte(b));
            base_px[offset + 3u] = static_cast<std::byte>(255);
            emis_px[offset + 0u] = static_cast<std::byte>(toByte(er));
            emis_px[offset + 1u] = static_cast<std::byte>(toByte(eg));
            emis_px[offset + 2u] = static_cast<std::byte>(toByte(eb));
            emis_px[offset + 3u] = static_cast<std::byte>(255);
        }
    }
    return { textureFromImage(base_image), textureFromImage(emis_image) };
}

/**
 * @brief Evaluates the procedural twilight sky in linear light for a unit world direction.
 *
 * @details
 * - The cool-blue base deepens toward the zenith; the violet-to-ember sunset band lives on the sun side so the
 *   anti-solar half stays a saturated blue instead of a neutral grey wash.
 * - Clouds are sampled from a 3D direction field so they wrap seamlessly over all six cube faces and do not pinch at
 *   the poles, and their lighting shifts from cool violet to warm gold as they face the sun.
 *
 * @param direction Unit direction from the viewer into the sky.
 * @param sun_dir   Unit direction toward the sun.
 * @return Linear RGB colour (possibly above 1 at the sun disc).
 */
vn::math::Vec3f skyColor(const vn::math::Vec3f& direction, const vn::math::Vec3f& sun_dir) noexcept
{
    using vn::math::Vec3f;
    const float up     = std::clamp(direction.z, -1.0f, 1.0f);
    const float height = std::max(up, 0.0f);

    const Vec3f horizon_cool{ 0.085f, 0.115f, 0.265f };
    const Vec3f mid{ 0.036f, 0.075f, 0.205f };
    const Vec3f zenith{ 0.007f, 0.016f, 0.058f };
    const float low_t = smoothStep(0.0f, 0.38f, height);
    Vec3f       col{ mix(horizon_cool.x, mid.x, low_t), mix(horizon_cool.y, mid.y, low_t), mix(horizon_cool.z, mid.z, low_t) };
    const float high_t = smoothStep(0.32f, 0.95f, height);
    col                = Vec3f{ mix(col.x, zenith.x, high_t), mix(col.y, zenith.y, high_t), mix(col.z, zenith.z, high_t) };

    const float horizontal     = std::sqrt(direction.x * direction.x + direction.y * direction.y);
    const float sun_horizontal = std::sqrt(sun_dir.x * sun_dir.x + sun_dir.y * sun_dir.y);
    const float dot_h          = (direction.x * sun_dir.x + direction.y * sun_dir.y) / std::max(horizontal * sun_horizontal, 1e-5f);
    const float warm_side      = smoothStep(-0.35f, 0.95f, dot_h);
    const float sun_side       = smoothStep(0.15f, 0.95f, dot_h);
    const float horizon        = std::pow(1.0f - height, 2.4f);
    const Vec3f violet{ 0.26f, 0.15f, 0.34f };
    const Vec3f ember{ 1.05f, 0.30f, 0.085f };
    const float band      = horizon * smoothStep(-0.2f, 0.75f, dot_h);
    const Vec3f band_col  = violet + (ember - violet) * warm_side;
    col                   = col + (band_col - col) * band;
    const float low_sun   = horizon * sun_side;
    col                   = col + Vec3f{ 1.0f, 0.50f, 0.16f } * (low_sun * 0.35f);

    const float sd = std::max(0.0f, direction.dot(sun_dir));
    col            = col + Vec3f{ 1.0f, 0.36f, 0.11f } * (std::pow(sd, 5.0f) * 0.42f) + Vec3f{ 1.0f, 0.62f, 0.27f } * (std::pow(sd, 48.0f) * 0.72f) +
          Vec3f{ 1.0f, 0.88f, 0.66f } * (std::pow(sd, 900.0f) * 3.6f);

    const Vec3f warp{ fbm3(direction * 1.7f + Vec3f{ 3.1f, -1.4f, 0.7f }, 0x9E37u, 2) - 0.5f,
                      fbm3(direction * 1.7f + Vec3f{ -2.3f, 4.2f, -0.9f }, 0x51EDu, 2) - 0.5f,
                      fbm3(direction * 1.7f + Vec3f{ 0.5f, 1.1f, -3.6f }, 0x27D4u, 2) - 0.5f };
    float       cloud = fbm3(direction * 3.3f + warp * 1.1f, 0xC10D5u, 5);
    cloud             = std::clamp((cloud - 0.53f) / 0.16f, 0.0f, 1.0f);
    cloud             = cloud * cloud * (3.0f - 2.0f * cloud);
    cloud *= std::clamp(height * 10.0f, 0.0f, 1.0f);

    const Vec3f cloud_shadow{ 0.045f, 0.058f, 0.145f };
    const Vec3f cloud_mid{ 0.20f, 0.17f, 0.29f };
    const Vec3f cloud_lit{ 1.05f, 0.42f, 0.21f };
    const float lit       = std::clamp(std::pow(sd, 1.6f) * 0.85f + low_sun * 0.55f, 0.0f, 1.0f);
    const float cool_t    = smoothStep(0.0f, 0.55f, dot_h + 0.2f);
    const Vec3f base_tint{ mix(cloud_shadow.x, cloud_mid.x, cool_t), mix(cloud_shadow.y, cloud_mid.y, cool_t),
                           mix(cloud_shadow.z, cloud_mid.z, cool_t) };
    const float warm_t = warm_side * lit * 0.85f;
    const Vec3f cloud_col{ mix(base_tint.x, cloud_lit.x, warm_t), mix(base_tint.y, cloud_lit.y, warm_t),
                           mix(base_tint.z, cloud_lit.z, warm_t) };
    const float cloud_mix = cloud * 0.72f;
    col = Vec3f{ mix(col.x, cloud_col.x, cloud_mix), mix(col.y, cloud_col.y, cloud_mix), mix(col.z, cloud_col.z, cloud_mix) };

    // Sparse stars high in the darker part of the sky.
    if (up > 0.16f) {
        const float az  = std::atan2(direction.y, direction.x) / static_cast<float>(kTwoPi) + 0.5f;
        const float el  = std::asin(std::clamp(up, -1.0f, 1.0f)) / kPiF + 0.5f;
        const float star = hashCell(static_cast<int>(std::floor(az * 260.0f)), static_cast<int>(std::floor(el * 260.0f)), 0x57A45u);
        if (star > 0.9965f) {
            const float twinkle = (star - 0.9965f) / 0.0035f;
            col = col + Vec3f{ 0.80f, 0.86f, 1.0f } * (twinkle * (1.0f - cloud) * smoothStep(0.16f, 0.28f, up) * 0.85f);
        }
    }
    if (up < 0.0f) {
        const Vec3f ground_haze{ 0.022f, 0.030f, 0.050f };
        col = col + (ground_haze - col) * std::clamp(-up * 4.0f, 0.0f, 0.94f);
    }
    return col;
}

/**
 * @brief Builds the six-face golden-hour sky cube map with a full mip chain.
 *
 * @param size Edge length of one face in texels.
 * @return The complete cube map.
 */
vn::sptr<vn::graphics::CubeMap> buildSkyCubeMap(int size)
{
    const vn::math::Vec3f sun_dir = vn::math::Vec3f{ -0.55f, -0.38f, 0.42f }.normalized();
    const int             mips = vn::imaging::Image::mipCapacity(size, size);
    auto                  sky = vn::make_shared<vn::graphics::CubeMap>(size, vn::imaging::PixelFormat::Rgba8Srgb, mips);
    for (int face = 0; face < 6; ++face) {
        auto image = vn::make_shared<vn::imaging::Image>(size, size, vn::imaging::PixelFormat::Rgba8Srgb, 1);
        auto px = image->mipData(0);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const float s = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
                const float t = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
                const vn::math::Vec3f dir = skyDirection(face, s, t).normalized();
                const vn::math::Vec3f linear = skyColor(dir, sun_dir);
                const std::size_t offset = (static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4u;
                px[offset + 0u] = static_cast<std::byte>(toByte(srgbEncode(linear.x)));
                px[offset + 1u] = static_cast<std::byte>(toByte(srgbEncode(linear.y)));
                px[offset + 2u] = static_cast<std::byte>(toByte(srgbEncode(linear.z)));
                px[offset + 3u] = static_cast<std::byte>(255);
            }
        }
        const auto chain = vn::imaging::generateMipChain(*image, 0);
        sky->setFaceImage(static_cast<vn::graphics::CubeMap::Face>(face), chain);
    }
    return sky;
}

/**
 * @brief Creates one named PBR material with factor values and optional textures.
 *
 * @param name       Material name.
 * @param base       Linear base colour (alpha 1).
 * @param roughness  Roughness factor.
 * @param metallic   Metallic factor.
 * @param emissive   Emissive RGB plus strength in alpha.
 * @param double_sided Whether both faces are shaded (default false: back faces are culled).
 * @return The material.
 */
vn::sptr<vn::graphics::Material> makeMaterial(std::string_view name, vn::Colorf base, float roughness, float metallic = 0.0f,
                                              vn::Colorf emissive = vn::Colorf(0.0f, 0.0f, 0.0f, 0.0f), bool double_sided = false)
{
    auto material = vn::make_shared<vn::graphics::Material>();
    material->setName(vn::String::fromUtf8(name));
    material->setBaseColor(base);
    material->setRoughness(roughness);
    material->setMetallic(metallic);
    material->setEmissive(emissive);
    material->setDoubleSided(double_sided);
    return material;
}

/**
 * @brief Returns the tiling sampler shared by every generated surface map.
 *
 * @return Repeat-wrapped linear sampler with anisotropy and mip interpolation.
 */
vn::graphics::Sampler tilingSampler()
{
    vn::graphics::Sampler sampler;
    sampler.min_filter = vn::graphics::Sampler::Filter::Linear;
    sampler.mag_filter = vn::graphics::Sampler::Filter::Linear;
    sampler.mipmap_mode = vn::graphics::Sampler::MipmapMode::Linear;
    sampler.address_u = vn::graphics::Sampler::AddressMode::Repeat;
    sampler.address_v = vn::graphics::Sampler::AddressMode::Repeat;
    sampler.anisotropy = 4.0f;
    return sampler;
}

/**
 * @brief Binds procedural maps to a material's texture slots.
 *
 * @param material Material to fill.
 * @param maps     Surface maps; a null entry leaves its slot absent.
 * @param emissive Optional emissive map.
 */
void bindMaps(vn::graphics::Material& material, const SurfaceMaps& maps, vn::sptr<vn::graphics::Texture2D> emissive = {})
{
    const vn::graphics::Sampler sampler = tilingSampler();
    if (maps.base != nullptr) {
        material.setTexture(vn::graphics::TextureSlot::BaseColor, maps.base, sampler);
    }
    if (maps.metallic_roughness != nullptr) {
        material.setTexture(vn::graphics::TextureSlot::MetallicRoughness, maps.metallic_roughness, sampler);
    }
    if (maps.normal != nullptr) {
        material.setTexture(vn::graphics::TextureSlot::Normal, maps.normal, sampler);
        material.setNormalScale(1.0f);
    }
    if (emissive != nullptr) {
        material.setTexture(vn::graphics::TextureSlot::Emissive, std::move(emissive), sampler);
    }
}

} // namespace

GameAssets::GameAssets()
{
    // Procedural surface maps, each generated once and shared by every material that uses the pattern.
    const SurfaceMaps pavers = buildSurfaceMaps(256, 6.0f, [](float u, float v) { return samplePavers(0x51A7u, u, v); });
    const SurfaceMaps tiles  = buildSurfaceMaps(256, 5.0f, [](float u, float v) { return sampleTiles(0x7C31u, u, v); });
    const SurfaceMaps brick  = buildSurfaceMaps(256, 7.0f, [](float u, float v) { return sampleBrick(0x2B4Eu, u, v); });
    const SurfaceMaps wood   = buildSurfaceMaps(256, 4.0f, [](float u, float v) { return sampleWood(0x9D07u, u, v); });
    const SurfaceMaps stone  = buildSurfaceMaps(128, 3.0f, [](float u, float v) { return sampleStone(0x6E21u, u, v); });
    const SurfaceMaps plaster = buildSurfaceMaps(128, 3.0f, [](float u, float v) { return samplePlaster(0x3F19u, u, v); });
    const SurfaceMaps slate  = buildSurfaceMaps(128, 5.0f, [](float u, float v) { return sampleSlate(0x8B41u, u, v); });
    const SurfaceMaps bark   = buildSurfaceMaps(128, 5.0f, [](float u, float v) { return sampleBark(0xA24Du, u, v); });
    const SurfaceMaps foliage = buildSurfaceMaps(128, 3.0f, [](float u, float v) { return sampleFoliage(0x4C6Bu, u, v); });

    const auto white = vn::Colorf(1.0f, 1.0f, 1.0f, 1.0f);

    // Ground, paths and plaza.
    {
        auto ground = makeMaterial("gamedemo_ground", white, 1.0f);
        bindMaps(*ground, pavers);
        materials_[static_cast<std::size_t>(MaterialId::Ground)] = ground;

        auto path = makeMaterial("gamedemo_path", vn::Colorf(0.58f, 0.61f, 0.68f, 1.0f), 1.0f);
        bindMaps(*path, pavers);
        materials_[static_cast<std::size_t>(MaterialId::Path)] = path;

        auto plaza = makeMaterial("gamedemo_plaza", vn::Colorf(1.0f, 0.96f, 0.90f, 1.0f), 1.0f);
        bindMaps(*plaza, tiles);
        materials_[static_cast<std::size_t>(MaterialId::Plaza)] = plaza;
    }

    // Architecture.
    {
        auto perimeter = makeMaterial("gamedemo_perimeter", vn::Colorf(0.52f, 0.55f, 0.62f, 1.0f), 1.0f);
        bindMaps(*perimeter, stone);
        materials_[static_cast<std::size_t>(MaterialId::Perimeter)] = perimeter;

        auto wall_brick = makeMaterial("gamedemo_wall_brick", vn::Colorf(1.0f, 0.94f, 0.88f, 1.0f), 1.0f);
        bindMaps(*wall_brick, brick);
        materials_[static_cast<std::size_t>(MaterialId::WallBrick)] = wall_brick;

        auto wall_plaster = makeMaterial("gamedemo_wall_plaster", vn::Colorf(0.86f, 0.82f, 0.75f, 1.0f), 1.0f);
        bindMaps(*wall_plaster, plaster);
        materials_[static_cast<std::size_t>(MaterialId::WallPlaster)] = wall_plaster;

        auto partition = makeMaterial("gamedemo_partition", vn::Colorf(0.80f, 0.76f, 0.69f, 1.0f), 1.0f);
        bindMaps(*partition, plaster);
        materials_[static_cast<std::size_t>(MaterialId::Partition)] = partition;

        auto floor_stone = makeMaterial("gamedemo_floor_stone", vn::Colorf(0.93f, 0.91f, 0.87f, 1.0f), 1.0f);
        bindMaps(*floor_stone, tiles);
        materials_[static_cast<std::size_t>(MaterialId::FloorStone)] = floor_stone;

        auto floor_wood = makeMaterial("gamedemo_floor_wood", vn::Colorf(0.90f, 0.80f, 0.68f, 1.0f), 1.0f);
        bindMaps(*floor_wood, wood);
        materials_[static_cast<std::size_t>(MaterialId::FloorWood)] = floor_wood;

        auto stair_stone = makeMaterial("gamedemo_stair_stone", vn::Colorf(0.80f, 0.79f, 0.77f, 1.0f), 1.0f);
        bindMaps(*stair_stone, tiles);
        materials_[static_cast<std::size_t>(MaterialId::StairStone)] = stair_stone;

        auto stair_wood = makeMaterial("gamedemo_stair_wood", vn::Colorf(0.82f, 0.66f, 0.50f, 1.0f), 1.0f);
        bindMaps(*stair_wood, wood);
        materials_[static_cast<std::size_t>(MaterialId::StairWood)] = stair_wood;

        auto roof = makeMaterial("gamedemo_roof_slate", white, 1.0f);
        bindMaps(*roof, slate);
        materials_[static_cast<std::size_t>(MaterialId::RoofSlate)] = roof;
    }

    // Four building facade variants: wall colours, trim colours and lit-window patterns.
    {
        struct FacadeSpec
        {
            const char*   name;
            std::uint32_t seed;
            float         wall_r, wall_g, wall_b;
            float         trim_r, trim_g, trim_b;
            float         lit;
        };
        const FacadeSpec specs[4] = {
            { "gamedemo_building_0", 0x11111u, 0.62f, 0.48f, 0.38f, 0.84f, 0.80f, 0.72f, 0.55f },
            { "gamedemo_building_1", 0x22222u, 0.44f, 0.50f, 0.58f, 0.78f, 0.80f, 0.84f, 0.45f },
            { "gamedemo_building_2", 0x33333u, 0.55f, 0.47f, 0.40f, 0.86f, 0.82f, 0.74f, 0.60f },
            { "gamedemo_building_3", 0x44444u, 0.48f, 0.42f, 0.50f, 0.80f, 0.79f, 0.86f, 0.50f },
        };
        for (int index = 0; index < 4; ++index) {
            const FacadeSpec& spec = specs[index];
            auto maps = buildFacadeMaps(256, spec.seed, spec.wall_r, spec.wall_g, spec.wall_b, spec.trim_r, spec.trim_g, spec.trim_b, spec.lit);
            auto material = makeMaterial(spec.name, white, 0.86f, 0.0f, vn::Colorf(1.0f, 0.92f, 0.80f, 1.35f));
            bindMaps(*material, SurfaceMaps{ maps.first, {}, {} }, maps.second);
            materials_[static_cast<std::size_t>(MaterialId::Building0) + static_cast<std::size_t>(index)] = material;
        }
    }

    // Columns, monument and water.
    {
        auto column = makeMaterial("gamedemo_column_stone", vn::Colorf(0.94f, 0.92f, 0.88f, 1.0f), 1.0f);
        bindMaps(*column, stone);
        materials_[static_cast<std::size_t>(MaterialId::ColumnStone)] = column;

        auto monument = makeMaterial("gamedemo_monument_stone", vn::Colorf(0.78f, 0.80f, 0.82f, 1.0f), 1.0f);
        bindMaps(*monument, stone);
        materials_[static_cast<std::size_t>(MaterialId::MonumentStone)] = monument;

        materials_[static_cast<std::size_t>(MaterialId::MonumentOrb)] =
            makeMaterial("gamedemo_monument_orb", vn::Colorf(0.12f, 0.55f, 0.72f, 1.0f), 0.18f, 0.25f, vn::Colorf(0.25f, 0.78f, 1.0f, 1.8f));

        materials_[static_cast<std::size_t>(MaterialId::Water)] =
            makeMaterial("gamedemo_water", vn::Colorf(0.025f, 0.10f, 0.14f, 1.0f), 0.05f, 0.05f, vn::Colorf(0.02f, 0.10f, 0.13f, 0.8f));
    }

    // Vegetation, lamps, furniture and crates.
    {
        auto bark_mat = makeMaterial("gamedemo_bark", vn::Colorf(0.78f, 0.70f, 0.62f, 1.0f), 1.0f);
        bindMaps(*bark_mat, bark);
        materials_[static_cast<std::size_t>(MaterialId::Bark)] = bark_mat;

        auto leaf_a = makeMaterial("gamedemo_leaf_a", vn::Colorf(0.80f, 0.90f, 0.70f, 1.0f), 1.0f);
        bindMaps(*leaf_a, foliage);
        materials_[static_cast<std::size_t>(MaterialId::Leaf0)] = leaf_a;

        auto leaf_b = makeMaterial("gamedemo_leaf_b", vn::Colorf(0.62f, 0.78f, 0.56f, 1.0f), 1.0f);
        bindMaps(*leaf_b, foliage);
        materials_[static_cast<std::size_t>(MaterialId::Leaf1)] = leaf_b;

        materials_[static_cast<std::size_t>(MaterialId::LampMetal)] =
            makeMaterial("gamedemo_lamp_metal", vn::Colorf(0.10f, 0.11f, 0.13f, 1.0f), 0.36f, 0.85f);
        materials_[static_cast<std::size_t>(MaterialId::LampGlow)] =
            makeMaterial("gamedemo_lamp_glow", vn::Colorf(1.0f, 0.78f, 0.42f, 1.0f), 0.35f, 0.0f, vn::Colorf(1.0f, 0.72f, 0.34f, 1.45f));

        auto bench_wood = makeMaterial("gamedemo_bench_wood", vn::Colorf(0.78f, 0.58f, 0.42f, 1.0f), 1.0f);
        bindMaps(*bench_wood, wood);
        materials_[static_cast<std::size_t>(MaterialId::BenchWood)] = bench_wood;

        auto crate_a = makeMaterial("gamedemo_crate_0", vn::Colorf(0.84f, 0.66f, 0.46f, 1.0f), 1.0f);
        bindMaps(*crate_a, wood);
        materials_[static_cast<std::size_t>(MaterialId::CrateWood0)] = crate_a;

        auto crate_b = makeMaterial("gamedemo_crate_1", vn::Colorf(0.62f, 0.48f, 0.34f, 1.0f), 1.0f);
        bindMaps(*crate_b, wood);
        materials_[static_cast<std::size_t>(MaterialId::CrateWood1)] = crate_b;
    }

    // Transparent glazing and the custom-program particle draw.
    {
        auto glass = makeMaterial("gamedemo_window_glass", vn::Colorf(0.32f, 0.42f, 0.52f, 0.26f), 0.06f, 0.0f, vn::Colorf(0.45f, 0.28f, 0.12f, 0.35f), true);
        glass->setAlphaMode(vn::graphics::AlphaMode::Blend);
        materials_[static_cast<std::size_t>(MaterialId::WindowGlass)] = glass;

        auto rail_glass = makeMaterial("gamedemo_railing_glass", vn::Colorf(0.45f, 0.55f, 0.62f, 0.18f), 0.08f, 0.0f, vn::Colorf(0.0f, 0.0f, 0.0f, 0.0f), true);
        rail_glass->setAlphaMode(vn::graphics::AlphaMode::Blend);
        materials_[static_cast<std::size_t>(MaterialId::RailingGlass)] = rail_glass;

        auto particle = makeMaterial("gamedemo_particle", white, 1.0f, 0.0f, vn::Colorf(0.0f, 0.0f, 0.0f, 0.0f), true);
        particle->setAlphaMode(vn::graphics::AlphaMode::Blend);
        materials_[static_cast<std::size_t>(MaterialId::Particle)] = particle;
    }

    sky_ = buildSkyCubeMap(256);
}

GameAssets::~GameAssets() = default;

vn::sptr<vn::graphics::Material> GameAssets::material(MaterialId id) const
{
    return materials_[static_cast<std::size_t>(id)];
}

const vn::sptr<vn::graphics::CubeMap>& GameAssets::sky() const noexcept
{
    return sky_;
}

} // namespace gamedemo
