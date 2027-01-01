#pragma once

#include <vine/math/Vector3.hpp>

namespace gamedemo
{

/**
 * @brief Maps a cube-map face texel to the world direction sampled there.
 *
 * @details
 * - Uses Vulkan's cube-map face selection table (+X, -X, +Y, -Y, +Z, -Z) so adjacent faces meet on the same world
 *   direction along every shared edge: `s` and `t` grow with the image's right and down axes, and `t = 0` is the top
 *   row.
 * - A face whose vertical axis is flipped against that table shifts every texture behind the edge and makes the sky
 *   jump when the camera crosses into it.
 *
 * @param face Face index in CubeMap::Face order (+X, -X, +Y, -Y, +Z, -Z).
 * @param s    Texel S coordinate in [0, 1].
 * @param t    Texel T coordinate in [0, 1] (0 = top image row).
 * @return World direction (not yet normalized).
 */
inline vn::math::Vec3f skyDirection(int face, float s, float t) noexcept
{
    const float a = 2.0f * s - 1.0f;
    const float b = 2.0f * t - 1.0f;
    switch (face) {
    case 0: return vn::math::Vec3f{ 1.0f, -b, -a };
    case 1: return vn::math::Vec3f{ -1.0f, -b, a };
    case 2: return vn::math::Vec3f{ a, 1.0f, b };
    case 3: return vn::math::Vec3f{ a, -1.0f, -b };
    case 4: return vn::math::Vec3f{ a, -b, 1.0f };
    default: return vn::math::Vec3f{ -a, -b, -1.0f };
    }
}

} // namespace gamedemo
