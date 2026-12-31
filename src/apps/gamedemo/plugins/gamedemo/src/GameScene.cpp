#include "GameScene.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/Cylinder.hpp>
#include <vine/models/Sphere.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Light.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MatrixTransform.hpp>
#include <vine/graphics/Scene.hpp>

#include <gamedemo/kit/Level.hpp>

namespace gamedemo
{

namespace
{

using vn::math::Vec3d;

/**
 * @brief Creates one named material with a base colour and roughness.
 *
 * @param name      Material name.
 * @param color     Linear base colour.
 * @param roughness Perceived roughness in [0, 1].
 * @param metallic  Metallic factor in [0, 1].
 * @param emissive  Linear emissive colour plus strength in alpha; all-zero leaves the surface non-emissive.
 * @return The new material.
 */
vn::sptr<vn::graphics::Material> makeMaterial(const std::string& name, const vn::Colorf& color, float roughness, float metallic = 0.0f,
                                              const vn::Colorf& emissive = vn::Colorf(0.0f, 0.0f, 0.0f, 0.0f))
{
    auto material = vn::make_shared<vn::graphics::Material>();
    material->setName(vn::String::fromUtf8(std::string_view(name)));
    material->setBaseColor(color);
    material->setRoughness(roughness);
    material->setMetallic(metallic);
    material->setEmissive(emissive);
    return material;
}

/**
 * @brief The shared material set of the demo scene.
 *
 * @details
 * - One material per colour role, not one per node: every tree, lamp and building of a palette slot draws with the
 *   same material asset, which keeps the content's material count small and lets the backend reuse its per-material
 *   state across the whole town.
 */
struct MaterialPalette
{
    vn::sptr<vn::graphics::Material> ground;
    vn::sptr<vn::graphics::Material> path;
    vn::sptr<vn::graphics::Material> plaza;
    vn::sptr<vn::graphics::Material> perimeter;
    vn::sptr<vn::graphics::Material> roof;
    vn::sptr<vn::graphics::Material> column;
    vn::sptr<vn::graphics::Material> bench;
    vn::sptr<vn::graphics::Material> trunk;
    vn::sptr<vn::graphics::Material> canopy_a;
    vn::sptr<vn::graphics::Material> canopy_b;
    vn::sptr<vn::graphics::Material> lamp_post;
    vn::sptr<vn::graphics::Material> lamp_globe;
    vn::sptr<vn::graphics::Material> monument_base;
    vn::sptr<vn::graphics::Material> monument_pedestal;
    vn::sptr<vn::graphics::Material> monument_pillar;
    vn::sptr<vn::graphics::Material> monument_orb;
    std::array<vn::sptr<vn::graphics::Material>, 6> buildings;
    std::array<vn::sptr<vn::graphics::Material>, 2> crates;
};

/**
 * @brief Builds the demo's shared material palette.
 *
 * @return The palette value; every material is created once here.
 */
MaterialPalette makePalette()
{
    MaterialPalette palette;
    palette.ground            = makeMaterial("gamedemo_ground", vn::Colorf(0.33f, 0.36f, 0.40f, 1.0f), 0.92f);
    palette.path              = makeMaterial("gamedemo_path", vn::Colorf(0.29f, 0.31f, 0.34f, 1.0f), 0.9f);
    palette.plaza             = makeMaterial("gamedemo_plaza", vn::Colorf(0.56f, 0.54f, 0.49f, 1.0f), 0.9f);
    palette.perimeter         = makeMaterial("gamedemo_perimeter", vn::Colorf(0.22f, 0.24f, 0.29f, 1.0f), 0.9f);
    palette.roof              = makeMaterial("gamedemo_roof", vn::Colorf(0.23f, 0.25f, 0.29f, 1.0f), 0.9f);
    palette.column            = makeMaterial("gamedemo_column", vn::Colorf(0.74f, 0.71f, 0.64f, 1.0f), 0.85f);
    palette.bench             = makeMaterial("gamedemo_bench", vn::Colorf(0.46f, 0.31f, 0.19f, 1.0f), 0.86f);
    palette.trunk             = makeMaterial("gamedemo_trunk", vn::Colorf(0.36f, 0.25f, 0.16f, 1.0f), 0.9f);
    palette.canopy_a          = makeMaterial("gamedemo_canopy_a", vn::Colorf(0.20f, 0.48f, 0.22f, 1.0f), 0.9f);
    palette.canopy_b          = makeMaterial("gamedemo_canopy_b", vn::Colorf(0.26f, 0.58f, 0.26f, 1.0f), 0.9f);
    palette.lamp_post         = makeMaterial("gamedemo_lamp_post", vn::Colorf(0.18f, 0.19f, 0.22f, 1.0f), 0.5f, 0.6f);
    palette.lamp_globe        = makeMaterial("gamedemo_lamp_globe", vn::Colorf(1.0f, 0.86f, 0.52f, 1.0f), 0.4f, 0.0f,
                                             vn::Colorf(1.0f, 0.78f, 0.42f, 2.0f));
    palette.monument_base     = makeMaterial("gamedemo_monument_base", vn::Colorf(0.62f, 0.60f, 0.55f, 1.0f), 0.85f);
    palette.monument_pedestal = makeMaterial("gamedemo_monument_pedestal", vn::Colorf(0.55f, 0.54f, 0.50f, 1.0f), 0.8f);
    palette.monument_pillar   = makeMaterial("gamedemo_monument_pillar", vn::Colorf(0.70f, 0.68f, 0.62f, 1.0f), 0.7f, 0.2f);
    palette.monument_orb      = makeMaterial("gamedemo_monument_orb", vn::Colorf(0.35f, 0.75f, 0.85f, 1.0f), 0.25f, 0.0f,
                                             vn::Colorf(0.25f, 0.70f, 0.85f, 2.2f));

    const std::array<vn::Colorf, 6> building_colors{
        vn::Colorf(0.62f, 0.45f, 0.35f, 1.0f),
        vn::Colorf(0.45f, 0.53f, 0.63f, 1.0f),
        vn::Colorf(0.58f, 0.51f, 0.41f, 1.0f),
        vn::Colorf(0.40f, 0.55f, 0.51f, 1.0f),
        vn::Colorf(0.52f, 0.47f, 0.60f, 1.0f),
        vn::Colorf(0.64f, 0.55f, 0.43f, 1.0f),
    };
    for (std::size_t i = 0; i < palette.buildings.size(); ++i) {
        palette.buildings[i] = makeMaterial("gamedemo_building_" + std::to_string(i), building_colors[i], 0.84f);
    }
    palette.crates[0] = makeMaterial("gamedemo_crate_0", vn::Colorf(0.72f, 0.48f, 0.24f, 1.0f), 0.88f);
    palette.crates[1] = makeMaterial("gamedemo_crate_1", vn::Colorf(0.58f, 0.40f, 0.23f, 1.0f), 0.88f);
    return palette;
}

/**
 * @brief Adds one placed geometry part to a block group.
 *
 * @param group    Group receiving the part node.
 * @param name     Node and geometry name.
 * @param center   World-space centre of the shape.
 * @param geometry Geometry leaf to place.
 */
void addPart(vn::graphics::Group& group, const std::string& name, const Vec3d& center, vn::sptr<vn::graphics::Geometry> geometry)
{
    const auto text = vn::String::fromUtf8(std::string_view(name));
    geometry->setName(text);
    auto node = vn::make_shared<vn::graphics::MatrixTransform>();
    node->setName(text);
    node->setMatrix(vn::math::translate(center));
    node->addChild(std::move(geometry));
    group.addChild(std::move(node));
}

/**
 * @brief Adds one axis-aligned box part using a shared material.
 *
 * @param group    Group receiving the part node.
 * @param name     Node and geometry name.
 * @param center   World-space centre of the box.
 * @param half     Half extents along X / Y / Z.
 * @param material Shared material of the part.
 */
void addBoxPart(vn::graphics::Group& group, const std::string& name, const Vec3d& center, const Vec3d& half,
                const vn::sptr<vn::graphics::Material>& material)
{
    auto box = vn::make_shared<vn::models::Box>(static_cast<float>(half.x * 2.0), static_cast<float>(half.y * 2.0),
                                                static_cast<float>(half.z * 2.0));
    auto geometry = vn::graphics::geometryFromShape(*box);
    geometry->setMaterial(material);
    addPart(group, name, center, std::move(geometry));
}

/**
 * @brief Adds one vertical cylinder part centred at @p center using a shared material.
 *
 * @param group    Group receiving the part node.
 * @param name     Node and geometry name.
 * @param center   World-space centre of the cylinder.
 * @param radius   Cylinder radius.
 * @param height   Full cylinder height.
 * @param material Shared material of the part.
 */
void addCylinderPart(vn::graphics::Group& group, const std::string& name, const Vec3d& center, double radius, double height,
                     const vn::sptr<vn::graphics::Material>& material)
{
    auto cylinder = vn::make_shared<vn::models::Cylinder>(static_cast<float>(radius), static_cast<float>(height));
    auto geometry = vn::graphics::geometryFromShape(*cylinder);
    geometry->setMaterial(material);
    addPart(group, name, center, std::move(geometry));
}

/**
 * @brief Adds one sphere part centred at @p center using a shared material.
 *
 * @param group    Group receiving the part node.
 * @param name     Node and geometry name.
 * @param center   World-space centre of the sphere.
 * @param radius   Sphere radius.
 * @param material Shared material of the part.
 */
void addSpherePart(vn::graphics::Group& group, const std::string& name, const Vec3d& center, double radius,
                   const vn::sptr<vn::graphics::Material>& material)
{
    auto sphere = vn::make_shared<vn::models::Sphere>(static_cast<float>(radius));
    auto geometry = vn::graphics::geometryFromShape(*sphere);
    geometry->setMaterial(material);
    addPart(group, name, center, std::move(geometry));
}

/**
 * @brief Builds one block group, choosing box, cylinder and sphere parts by block kind.
 *
 * @param block   Level block to build.
 * @param index   Ordinal of the block in the level's block list.
 * @param palette Shared materials of the scene.
 * @return The group owning the block's part nodes.
 */
vn::sptr<vn::graphics::Group> buildBlockNode(const kit::Block& block, std::size_t index, const MaterialPalette& palette)
{
    auto group = vn::make_shared<vn::graphics::Group>();
    group->setName(vn::String::fromUtf8(std::string_view(block.name)));

    const Vec3d& center = block.center;
    const Vec3d& half   = block.half_extent;
    switch (block.kind) {
    case kit::BlockKind::Ground: addBoxPart(*group, block.name, center, half, palette.ground); break;
    case kit::BlockKind::Path: addBoxPart(*group, block.name, center, half, palette.path); break;
    case kit::BlockKind::Plaza: addBoxPart(*group, block.name, center, half, palette.plaza); break;
    case kit::BlockKind::Perimeter: addBoxPart(*group, block.name, center, half, palette.perimeter); break;
    case kit::BlockKind::Crate: addBoxPart(*group, block.name, center, half, palette.crates[index % palette.crates.size()]); break;
    case kit::BlockKind::Bench: addBoxPart(*group, block.name, center, half, palette.bench); break;
    case kit::BlockKind::Building:
        addBoxPart(*group, block.name + "_body", center, half, palette.buildings[index % palette.buildings.size()]);
        addBoxPart(*group, block.name + "_roof", Vec3d{ center.x, center.y, center.z + half.z + 0.18 },
                   Vec3d{ half.x + 0.25, half.y + 0.25, 0.18 }, palette.roof);
        break;
    case kit::BlockKind::Column:
        addCylinderPart(*group, block.name, center, half.x, half.z * 2.0, palette.column);
        break;
    case kit::BlockKind::Tree:
        addCylinderPart(*group, block.name + "_trunk", center, half.x * 0.75, half.z * 2.0, palette.trunk);
        addSpherePart(*group, block.name + "_canopy_a", Vec3d{ center.x, center.y, center.z + half.z + 0.9 }, 1.7, palette.canopy_a);
        addSpherePart(*group, block.name + "_canopy_b", Vec3d{ center.x, center.y, center.z + half.z + 2.0 }, 1.15, palette.canopy_b);
        break;
    case kit::BlockKind::Lamp:
        addCylinderPart(*group, block.name + "_post", center, half.x * 0.55, half.z * 2.0, palette.lamp_post);
        addSpherePart(*group, block.name + "_globe", Vec3d{ center.x, center.y, center.z + half.z + 0.25 }, 0.35,
                      palette.lamp_globe);
        break;
    case kit::BlockKind::Monument:
        addCylinderPart(*group, block.name + "_base", Vec3d{ center.x, center.y, 0.25 }, 2.2, 0.5, palette.monument_base);
        addCylinderPart(*group, block.name + "_pedestal", Vec3d{ center.x, center.y, 1.1 }, 1.4, 1.2, palette.monument_pedestal);
        addCylinderPart(*group, block.name + "_pillar", Vec3d{ center.x, center.y, 3.2 }, 0.55, 3.0, palette.monument_pillar);
        addSpherePart(*group, block.name + "_orb", Vec3d{ center.x, center.y, 5.3 }, 0.95, palette.monument_orb);
        break;
    }
    return group;
}

} // namespace

vn::sptr<vn::graphics::Group> buildSceneRoot(const kit::Level& level)
{
    const MaterialPalette palette = makePalette();
    auto                  root    = vn::make_shared<vn::graphics::Group>();
    root->setName(u8"gamedemo_world");
    const auto& blocks = level.blocks();
    for (std::size_t index = 0; index < blocks.size(); ++index) {
        root->addChild(buildBlockNode(blocks[index], index, palette));
    }
    return root;
}

void addSceneLighting(vn::graphics::Scene& scene)
{
    auto ambient = vn::graphics::Light::createAmbient();
    ambient->setName(u8"gamedemo_ambient");
    ambient->setColor(vn::Colorf(0.72f, 0.78f, 0.88f, 1.0f));
    ambient->setIntensity(0.36f);
    scene.addLight(ambient);

    // One fixed shadow-casting sun above the scene; it travels along the direction, so +Z is up and the source sits
    // above and to the south-west. Shadows fall towards the north-east, visible from the southern spawn.
    auto sun = vn::graphics::Light::createDirectional(Vec3d{ 0.42, 0.50, -0.76 }.normalized());
    sun->setName(u8"gamedemo_sun");
    sun->setColor(vn::Colorf(1.0f, 0.96f, 0.90f, 1.0f));
    sun->setIntensity(1.05f);
    sun->setShadowResolution(2048);
    sun->setShadowBias(0.0015f);
    sun->setCastShadow(true);
    scene.addLight(sun);

    auto fill = vn::graphics::Light::createDirectional(Vec3d{ -0.45, -0.55, -0.35 }.normalized());
    fill->setName(u8"gamedemo_fill");
    fill->setColor(vn::Colorf(0.72f, 0.80f, 1.0f, 1.0f));
    fill->setIntensity(0.32f);
    scene.addLight(fill);

    // Two warm point lights over the plaza accent the monument, trees and benches without changing the daytime rig.
    auto plaza_west = vn::graphics::Light::createPoint(Vec3d{ -10.0, 10.0, 5.0 }, 24.0f);
    plaza_west->setName(u8"gamedemo_plaza_west");
    plaza_west->setColor(vn::Colorf(1.0f, 0.78f, 0.50f, 1.0f));
    plaza_west->setIntensity(0.55f);
    scene.addLight(plaza_west);

    auto plaza_east = vn::graphics::Light::createPoint(Vec3d{ 10.0, 10.0, 5.0 }, 24.0f);
    plaza_east->setName(u8"gamedemo_plaza_east");
    plaza_east->setColor(vn::Colorf(1.0f, 0.78f, 0.50f, 1.0f));
    plaza_east->setIntensity(0.55f);
    scene.addLight(plaza_east);
}

} // namespace gamedemo
