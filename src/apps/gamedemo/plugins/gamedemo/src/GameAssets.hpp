#pragma once

#include <array>
#include <cstdint>

#include <vine/Ptr.hpp>

namespace vn::graphics
{
class CubeMap;
class Material;
} // namespace vn::graphics

namespace gamedemo
{

/**
 * @brief Material roles of the demo scene, one shared material each.
 *
 * @details
 * - Materials are keyed by ROLE, not by node: every wall of a kind, every tree or every lamp batch draws with the
 *   palette entry for its role, keeping material state count low and draw batches large.
 */
enum class MaterialId : std::uint8_t
{
    Ground,
    Path,
    Plaza,
    Perimeter,
    WallBrick,
    WallPlaster,
    Partition,
    FloorStone,
    FloorWood,
    StairStone,
    StairWood,
    RoofSlate,
    Building0,
    Building1,
    Building2,
    Building3,
    ColumnStone,
    MonumentStone,
    MonumentOrb,
    Water,
    Bark,
    Leaf0,
    Leaf1,
    LampMetal,
    LampGlow,
    BenchWood,
    CrateWood0,
    CrateWood1,
    WindowGlass,
    RailingGlass,
    Particle,
    Count
};

/**
 * @brief Owns the generated PBR materials, procedural textures and sky cube map of the demo.
 *
 * @details
 * - Everything is generated from code with deterministic noise: no asset files are read, so the demo ships as one
 *   self-contained product and start-up does not depend on a working directory or copied data.
 * - Base colour and emissive images are sRGB; metallic-roughness and normal images are linear, matching the
 *   material slot contract. Every 2D texture carries a generated mip chain so tiling ground stays stable at distance.
 */
class GameAssets
{
  public:
    GameAssets();
    ~GameAssets();

    GameAssets(const GameAssets&)            = delete;
    GameAssets& operator=(const GameAssets&) = delete;

  public:
    /**
     * @brief Returns the shared material of one role.
     *
     * @param id Material role.
     * @return The material; never null for a valid @p id.
     */
    vn::sptr<vn::graphics::Material> material(MaterialId id) const;

    /**
     * @brief Returns the procedural sky cube map, authored in world directions.
     *
     * @return The sky map; complete with all six faces and mips.
     */
    const vn::sptr<vn::graphics::CubeMap>& sky() const noexcept;

  private:
    std::array<vn::sptr<vn::graphics::Material>, static_cast<std::size_t>(MaterialId::Count)> materials_{};
    vn::sptr<vn::graphics::CubeMap>                                                     sky_;
};

} // namespace gamedemo
