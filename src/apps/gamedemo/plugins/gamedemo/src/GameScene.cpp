#include "GameScene.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Colorf.hpp>
#include <vine/String.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Light.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MatrixTransform.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/RenderState.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/StateNode.hpp>

#include <gamedemo/kit/Level.hpp>

#include "GameAssets.hpp"
#include "GameMesh.hpp"

namespace gamedemo
{

namespace
{

/// Two pi constant for procedural ring placement and deterministic decoration.
constexpr double kTwoPi = 6.28318530717958647692;

/// Number of fireflies floating in the plaza.
constexpr int kFireflyCount = 220;

/// Base number of floating lanterns per stress level.
constexpr int kLanternsPerStress = 90;

/// Unit prototype shapes used by instanced draws.
enum class UnitShape : std::uint8_t
{
    Cylinder,
    SphereSmooth,
    SphereTiny,
};

/// Unit prototype meshes, generated once per build.
struct UnitMeshes
{
    MeshData cylinder;
    MeshData sphere_smooth;
    MeshData sphere_tiny;
};

/// One pending instance of a unit prototype.
struct InstanceBatch
{
    UnitShape          shape{ UnitShape::Cylinder };
    MaterialId         material{ MaterialId::Ground };
    std::vector<float> matrices;
};

/// One glowing additive point sprite (lamp halo, monument glow or firefly).
struct GlowPoint
{
    Vec3f position{};
    float r{ 1.0f };
    float g{ 0.8f };
    float b{ 0.5f };
    float a{ 0.6f };
    float size{ 1.0f };
};

/// One animated halo ring around the monument orb.
struct PendingRing
{
    double     major_radius{ 1.5 };
    double     minor_radius{ 0.05 };
    MaterialId material{ MaterialId::MonumentOrb };
    Vec3d      center{};
    double     tilt{ 1.0 };
    double     speed{ 0.5 };
    double     phase{ 0.0 };
};

/// One built halo ring kept for per-frame matrix updates.
struct RingAnimation
{
    vn::sptr<vn::graphics::MatrixTransform> node;
    Vec3d                                  center{};
    double                                 tilt{ 1.0 };
    double                                 speed{ 0.5 };
    double                                 phase{ 0.0 };
};

/// A deterministic hash in [0, 1) used for decorative scatter.
float scatter(int index, std::uint32_t salt) noexcept
{
    std::uint32_t h = static_cast<std::uint32_t>(index) * 0x9E3779B1u ^ salt * 0x85EBCA77u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return static_cast<float>(h & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

/**
 * @brief Builds the four prototype meshes shared by instanced draws.
 *
 * @return The unit meshes.
 */
UnitMeshes buildUnitMeshes()
{
    UnitMeshes units;
    addCylinder(units.cylinder, Vec3d{ 0.0, 0.0, -0.5 }, 1.0, 1.0, 1.0, 1.0, 24);
    addSphere(units.sphere_smooth, Vec3d{ 0.0, 0.0, 0.0 }, Vec3d{ 1.0, 1.0, 1.0 }, 1.0, 1.0, 24, 12);
    addSphere(units.sphere_tiny, Vec3d{ 0.0, 0.0, 0.0 }, Vec3d{ 1.0, 1.0, 1.0 }, 1.0, 1.0, 12, 8);
    return units;
}

/**
 * @brief Returns the unit prototype of a shape.
 *
 * @param units Prototype meshes.
 * @param shape Shape key.
 * @return The mesh data.
 */
const MeshData& unitMesh(const UnitMeshes& units, UnitShape shape) noexcept
{
    switch (shape) {
    case UnitShape::Cylinder: return units.cylinder;
    case UnitShape::SphereSmooth: return units.sphere_smooth;
    case UnitShape::SphereTiny: return units.sphere_tiny;
    }
    return units.cylinder;
}

/**
 * @brief Appends one instance transform to a shape/material batch, creating the batch when needed.
 *
 * @param batches Batches collected for the scene.
 * @param shape   Unit shape of the instance.
 * @param material Material of the instance.
 * @param matrix  Instance placement.
 */
void addInstance(std::vector<InstanceBatch>& batches, UnitShape shape, MaterialId material, const Mat4d& matrix)
{
    for (InstanceBatch& batch : batches) {
        if (batch.shape == shape && batch.material == material) {
            appendInstanceMatrix(matrix, batch.matrices);
            return;
        }
    }
    InstanceBatch batch;
    batch.shape = shape;
    batch.material = material;
    appendInstanceMatrix(matrix, batch.matrices);
    batches.push_back(std::move(batch));
}

/**
 * @brief Builds a translate-and-scale transform.
 *
 * @param center World position of the unit shape's origin.
 * @param scale  Scale along X / Y / Z.
 * @return The transform.
 */
Mat4d placeScaled(const Vec3d& center, const Vec3d& scale)
{
    return vn::math::translate(center) * vn::math::scale(scale.x, scale.y, scale.z);
}

/**
 * @brief Builds the custom point-sprite program shared by halos and fireflies.
 *
 * @details
 * - The vertex stage reads position (location 0), vertex colour (location 2) and a custom scalar point size
 *   (location 3) and scales the sprite by perspective distance; the fragment stage paints a soft radial falloff.
 * - Blending is stated by the caller's StateNode (additive), so the program only outputs the lit contribution.
 *
 * @return The shader program.
 */
vn::sptr<vn::graphics::ShaderProgram> makePointSpriteProgram()
{
    using vn::graphics::ShaderProgram;
    using vn::graphics::ShaderStage;
    using vn::graphics::ShaderStageType;

    auto program = vn::make_shared<ShaderProgram>();
    program->setName(u8"gamedemo_glow_points");
    ShaderStage vertex;
    vertex.type   = ShaderStageType::Vertex;
    vertex.source = u8"#version 450\n"
                    u8"layout(push_constant) uniform PushConstants { mat4 projection; mat4 modelView; } pc;\n"
                    u8"layout(location = 0) in vec3 vn_Vertex;\n"
                    u8"layout(location = 2) in vec4 vn_Color;\n"
                    u8"layout(location = 3) in float vn_PointSize;\n"
                    u8"layout(location = 0) out vec4 vColor;\n"
                    u8"void main()\n"
                    u8"{\n"
                    u8"    vec4 view_pos = pc.modelView * vec4(vn_Vertex, 1.0);\n"
                    u8"    gl_Position = pc.projection * view_pos;\n"
                    u8"    gl_PointSize = clamp(vn_PointSize * 300.0 / max(-view_pos.z, 0.3), 2.0, 180.0);\n"
                    u8"    vColor = vn_Color;\n"
                    u8"}\n";
    program->addStage(vertex);
    ShaderStage fragment;
    fragment.type   = ShaderStageType::Fragment;
    fragment.source = u8"#version 450\n"
                      u8"layout(location = 0) in vec4 vColor;\n"
                      u8"layout(location = 0) out vec4 outColor;\n"
                      u8"void main()\n"
                      u8"{\n"
                      u8"    vec2 p = gl_PointCoord * 2.0 - 1.0;\n"
                      u8"    float r2 = dot(p, p);\n"
                      u8"    if (r2 > 1.0) discard;\n"
                      u8"    float glow = pow(1.0 - r2, 2.4);\n"
                      u8"    outColor = vec4(vColor.rgb * vColor.a * glow, 0.0);\n"
                      u8"}\n";
    program->addStage(fragment);
    return program;
}

/**
 * @brief Creates a points geometry for the custom glow-point program.
 *
 * @param positions Position buffer (three floats per point).
 * @param colors    RGBA per point (four floats each).
 * @param sizes     World-space sprite size per point.
 * @param material  Material supplying the transparent queue membership and blend resolution.
 * @param program   Point sprite program.
 * @param name      Geometry name.
 * @return The geometry.
 */
vn::sptr<vn::graphics::Geometry> makeGlowPoints(const vn::sptr<vn::Buffer<float>>& positions, const std::vector<float>& colors,
                                                 const std::vector<float>& sizes, const vn::sptr<vn::graphics::Material>& material,
                                                 const vn::sptr<vn::graphics::ShaderProgram>& program, const char* name)
{
    auto geometry = vn::make_shared<vn::graphics::Geometry>();
    geometry->setName(vn::String::fromUtf8(std::string_view(name)));
    geometry->setPositions(positions);
    auto color_buffer = vn::make_shared<vn::Buffer<float>>(colors);
    geometry->setColors(color_buffer);
    geometry->addBuffer(3u, vn::graphics::AttributeChannel::packed(sizes, 1));
    vn::graphics::Primitive primitive;
    primitive.topology = vn::graphics::Topology::Points;
    primitive.program  = program;
    geometry->setPrimitive(0u, std::move(primitive));
    geometry->setMaterial(material);
    return geometry;
}

/**
 * @brief Adds the dusk lighting rig to a scene.
 *
 * @details
 * - Eight typed lights fill the shading ABI's slots: the warm shadow-casting sun, a cool fill, two plaza lamps, the
 *   monument's cyan glow, and three warm pavilion lights.
 * - The transparent companion scene uses the same rig without a shadow request on the sun (a transparent scene
 *   casts no shadow map; the map is rendered from the opaque content).
 *
 * @param scene          Scene receiving the lights.
 * @param cast_shadows   True for the opaque scene whose sun owns the shadow map.
 */
void addLightRig(vn::graphics::Scene& scene, bool cast_shadows)
{
    auto ambient = vn::graphics::Light::createAmbient();
    ambient->setName(u8"gamedemo_ambient");
    ambient->setColor(vn::Colorf(0.42f, 0.52f, 0.78f, 1.0f));
    ambient->setIntensity(0.36f);
    scene.addLight(ambient);

    const vn::math::Vec3d sun_direction = vn::math::Vec3d(0.55, 0.38, -0.42).normalized();
    auto sun = vn::graphics::Light::createDirectional(sun_direction);
    sun->setName(u8"gamedemo_sun");
    sun->setColor(vn::Colorf(1.0f, 0.80f, 0.58f, 1.0f));
    sun->setIntensity(2.15f);
    if (cast_shadows) {
        sun->setShadowResolution(2048);
        sun->setShadowBias(0.0015f);
        sun->setShadowStrength(1.0f);
        sun->setCastShadow(true);
    }
    scene.addLight(sun);

    const vn::math::Vec3d fill_direction = vn::math::Vec3d(-0.50, -0.40, -0.45).normalized();
    auto fill = vn::graphics::Light::createDirectional(fill_direction);
    fill->setName(u8"gamedemo_fill");
    fill->setColor(vn::Colorf(0.50f, 0.64f, 1.0f, 1.0f));
    fill->setIntensity(0.48f);
    scene.addLight(fill);

    const auto add_point = [&scene](const char8_t* name, const vn::math::Vec3d& position, float range, const vn::Colorf& color, float intensity) {
        auto light = vn::graphics::Light::createPoint(position, range);
        light->setName(name);
        light->setColor(color);
        light->setIntensity(intensity);
        scene.addLight(light);
    };
    add_point(u8"gamedemo_plaza_west", vn::math::Vec3d(-13.0, -8.0, 5.4), 32.0f, vn::Colorf(1.0f, 0.70f, 0.40f, 1.0f), 26.0f);
    add_point(u8"gamedemo_plaza_east", vn::math::Vec3d(13.0, -8.0, 5.4), 32.0f, vn::Colorf(1.0f, 0.70f, 0.40f, 1.0f), 26.0f);
    add_point(u8"gamedemo_monument_glow", vn::math::Vec3d(0.0, 0.0, 4.8), 26.0f, vn::Colorf(0.38f, 0.78f, 1.0f, 1.0f), 20.0f);
    add_point(u8"gamedemo_pavilion_ground", vn::math::Vec3d(0.0, 32.0, 2.65), 20.0f, vn::Colorf(1.0f, 0.68f, 0.38f, 1.0f), 22.0f);
    add_point(u8"gamedemo_pavilion_upper", vn::math::Vec3d(0.0, 31.0, 5.75), 18.0f, vn::Colorf(1.0f, 0.68f, 0.38f, 1.0f), 18.0f);
    add_point(u8"gamedemo_pavilion_stair", vn::math::Vec3d(10.6, 32.5, 4.6), 15.0f, vn::Colorf(1.0f, 0.74f, 0.46f, 1.0f), 12.0f);
}

/**
 * @brief Appends four bar boxes around a rectangular pane perimeter.
 *
 * @param batch        Mesh batch receiving the frame bars.
 * @param min          Pane minimum corner.
 * @param max          Pane maximum corner.
 * @param thin_axis    Axis along which the pane is thin (0 = X, 1 = Y, 2 = Z).
 * @param bar_width    Width of each frame bar.
 * @param expand       Outward expansion along the thin axis.
 */
void addPaneFrame(MeshData& batch, const Vec3d& min, const Vec3d& max, int thin_axis, double bar_width, double expand)
{
    double lo[3] = { min.x, min.y, min.z };
    double hi[3] = { max.x, max.y, max.z };
    lo[thin_axis] -= expand;
    hi[thin_axis] += expand;
    int u_axis = 0;
    int v_axis = 1;
    if (thin_axis == 0) {
        u_axis = 1;
        v_axis = 2;
    }
    else if (thin_axis == 1) {
        u_axis = 0;
        v_axis = 2;
    }
    else {
        u_axis = 0;
        v_axis = 1;
    }
    const double u0 = lo[u_axis];
    const double u1 = hi[u_axis];
    const double v0 = lo[v_axis];
    const double v1 = hi[v_axis];
    const BoxUv  uv{ 1.0, 1.0 };
    const auto   emit = [&](double ua, double ub, double va, double vb) {
        double a[3] = { lo[0], lo[1], lo[2] };
        double b[3] = { hi[0], hi[1], hi[2] };
        a[u_axis] = ua;
        b[u_axis] = ub;
        a[v_axis] = va;
        b[v_axis] = vb;
        addBox(batch, Vec3d{ a[0], a[1], a[2] }, Vec3d{ b[0], b[1], b[2] }, uv);
    };
    const double w = std::min(bar_width, 0.5 * (u1 - u0));
    const double h = std::min(bar_width, 0.5 * (v1 - v0));
    emit(u0, u1, v0, v0 + h);
    emit(u0, u1, v1 - h, v1);
    emit(u0, u0 + w, v0 + h, v1 - h);
    emit(u1 - w, u1, v0 + h, v1 - h);
}

} // namespace

struct GameScene::Impl
{
    GameSceneOptions             options;
    std::unique_ptr<GameAssets>  assets;
    std::vector<RingAnimation>   rings;
    vn::sptr<vn::Buffer<float>>  firefly_positions;
    std::vector<float>           firefly_base;
    std::vector<float>           firefly_phase;
    double                       elapsed{ 0.0 };

    void build(const kit::Level& level, vn::graphics::Scene& opaque_scene, vn::graphics::Scene& transparent_scene);
    void update(double delta_seconds);
};

void GameScene::Impl::build(const kit::Level& level, vn::graphics::Scene& opaque_scene, vn::graphics::Scene& transparent_scene)
{
    assets = std::make_unique<GameAssets>();
    rings.clear();

    auto opaque_root = vn::make_shared<vn::graphics::Group>();
    opaque_root->setName(u8"gamedemo_world");
    auto transparent_root = vn::make_shared<vn::graphics::Group>();
    transparent_root->setName(u8"gamedemo_transparent");
    opaque_scene.setRoot(opaque_root);
    transparent_scene.setRoot(transparent_root);

    constexpr std::size_t kMaterialCount = static_cast<std::size_t>(MaterialId::Count);
    std::array<MeshData, kMaterialCount> opaque_batches;
    std::array<MeshData, kMaterialCount> transparent_batches;
    std::vector<InstanceBatch>           instance_batches;
    std::vector<GlowPoint>               glow_points;
    std::vector<PendingRing>             pending_rings;

    const auto mat_index = [](MaterialId id) { return static_cast<std::size_t>(id); };
    const auto add_opaque_box = [&](MaterialId id, const Vec3d& min, const Vec3d& max, const BoxUv& uv) {
        addBox(opaque_batches[mat_index(id)], min, max, uv);
    };

    int tree_seed = 0;

    for (const kit::Block& block : level.blocks()) {
        const Vec3d min{ block.center.x - block.half_extent.x, block.center.y - block.half_extent.y, block.center.z - block.half_extent.z };
        const Vec3d max{ block.center.x + block.half_extent.x, block.center.y + block.half_extent.y, block.center.z + block.half_extent.z };

        switch (block.kind) {
        case kit::BlockKind::Ground:
            add_opaque_box(MaterialId::Ground, min, max, BoxUv{ 1.0 / 4.0, 1.0 / 4.0 });
            break;
        case kit::BlockKind::Path:
            add_opaque_box(MaterialId::Path, min, max, BoxUv{ 1.0 / 3.0, 1.0 / 3.0 });
            break;
        case kit::BlockKind::Plaza:
            add_opaque_box(MaterialId::Plaza, min, max, BoxUv{ 1.0 / 2.0, 1.0 / 2.0 });
            break;
        case kit::BlockKind::Perimeter:
            add_opaque_box(MaterialId::Perimeter, min, max, BoxUv{ 1.0 / 3.0, 1.0 / 3.0 });
            break;
        case kit::BlockKind::Building: {
            const MaterialId facade = static_cast<MaterialId>(static_cast<std::size_t>(MaterialId::Building0) + block.variant % 4u);
            add_opaque_box(facade, min, max, BoxUv{ 1.0 / 6.4, 1.0 / 6.0 });
            add_opaque_box(MaterialId::RoofSlate, Vec3d{ min.x - 0.35, min.y - 0.35, max.z }, Vec3d{ max.x + 0.35, max.y + 0.35, max.z + 0.32 },
                           BoxUv{ 1.0 / 2.0, 1.0 / 2.0 });
            break;
        }
        case kit::BlockKind::Wall:
            add_opaque_box(block.variant == 0u ? MaterialId::WallBrick : MaterialId::WallPlaster, min, max, BoxUv{ 1.0 / 2.0, 1.0 / 2.0 });
            break;
        case kit::BlockKind::Partition:
            add_opaque_box(MaterialId::Partition, min, max, BoxUv{ 1.0 / 2.0, 1.0 / 2.0 });
            break;
        case kit::BlockKind::Floor:
            add_opaque_box(block.variant == 0u ? MaterialId::FloorStone : MaterialId::FloorWood, min, max, BoxUv{ 1.0 / 2.0, 1.0 / 2.0 });
            break;
        case kit::BlockKind::Stair:
            add_opaque_box(block.variant == 0u ? MaterialId::StairStone : MaterialId::StairWood, min, max, BoxUv{ 1.0 / 1.5, 1.0 / 1.5 });
            break;
        case kit::BlockKind::Roof:
            add_opaque_box(MaterialId::RoofSlate, min, max, BoxUv{ 1.0 / 2.0, 1.0 / 2.0 });
            break;
        case kit::BlockKind::Window: {
            const int thin_axis = block.half_extent.x <= block.half_extent.y && block.half_extent.x <= block.half_extent.z ? 0
                                  : block.half_extent.y <= block.half_extent.z                                                     ? 1
                                                                                                                                      : 2;
            addBox(transparent_batches[mat_index(MaterialId::WindowGlass)], min, max, BoxUv{ 1.0, 1.0 });
            addPaneFrame(opaque_batches[mat_index(MaterialId::LampMetal)], min, max, thin_axis, 0.065, 0.015);
            break;
        }
        case kit::BlockKind::Railing: {
            const bool horizontal_long = block.half_extent.x >= block.half_extent.y;
            const double glass_z0 = min.z + 0.05;
            const double glass_z1 = max.z - 0.07;
            if (glass_z1 > glass_z0) {
                addBox(transparent_batches[mat_index(MaterialId::RailingGlass)], Vec3d{ min.x + 0.02, min.y + 0.02, glass_z0 },
                       Vec3d{ max.x - 0.02, max.y - 0.02, glass_z1 }, BoxUv{ 1.0, 1.0 });
            }
            const double expand = 0.025;
            const Vec3d  cap_min{ min.x - (horizontal_long ? 0.0 : expand), min.y - (horizontal_long ? expand : 0.0), max.z - 0.065 };
            const Vec3d  cap_max{ max.x + (horizontal_long ? 0.0 : expand), max.y + (horizontal_long ? expand : 0.0), max.z };
            addBox(opaque_batches[mat_index(MaterialId::LampMetal)], cap_min, cap_max, BoxUv{ 1.0, 1.0 });
            const Vec3d shoe_min{ min.x, min.y, min.z };
            const Vec3d shoe_max{ max.x, max.y, min.z + 0.06 };
            addBox(opaque_batches[mat_index(MaterialId::LampMetal)], shoe_min, shoe_max, BoxUv{ 1.0, 1.0 });
            break;
        }
        case kit::BlockKind::Column: {
            const double radius = std::min(block.half_extent.x, block.half_extent.y);
            const double height = max.z - min.z;
            MeshData&    batch = opaque_batches[mat_index(MaterialId::ColumnStone)];
            addCylinder(batch, Vec3d{ block.center.x, block.center.y, min.z }, radius, height,
                        std::max(1.0, std::round(kTwoPi * radius / 1.5)), std::max(1.0, std::round(height / 1.2)), 24);
            if (height > 0.4) {
                addTorus(batch, Vec3d{ block.center.x, block.center.y, min.z + 0.12 }, std::max(0.05, radius - 0.06), 0.06, 20, 8);
                addTorus(batch, Vec3d{ block.center.x, block.center.y, max.z - 0.12 }, std::max(0.05, radius - 0.06), 0.06, 20, 8);
            }
            break;
        }
        case kit::BlockKind::Crate: {
            const MaterialId wood = block.variant % 2u == 0u ? MaterialId::CrateWood0 : MaterialId::CrateWood1;
            add_opaque_box(wood, min, max, BoxUv{ 1.0 / 1.1, 1.0 / 1.1 });
            break;
        }
        case kit::BlockKind::Bench: {
            const bool   long_x = block.half_extent.x >= block.half_extent.y;
            const double seat_z0 = max.z - 0.13;
            addBox(opaque_batches[mat_index(MaterialId::BenchWood)], Vec3d{ min.x, min.y, seat_z0 }, max, BoxUv{ 1.0 / 1.0, 1.0 / 1.0 });
            const double leg_span = (long_x ? block.half_extent.x : block.half_extent.y) - 0.18;
            const double leg_half = 0.07;
            const double leg_z0 = min.z;
            const double leg_z1 = seat_z0;
            for (int side = -1; side <= 1; side += 2) {
                const double offset = static_cast<double>(side) * leg_span;
                if (long_x) {
                    addBox(opaque_batches[mat_index(MaterialId::LampMetal)], Vec3d{ block.center.x + offset - leg_half, min.y + 0.03, leg_z0 },
                           Vec3d{ block.center.x + offset + leg_half, max.y - 0.03, leg_z1 }, BoxUv{ 1.0, 1.0 });
                }
                else {
                    addBox(opaque_batches[mat_index(MaterialId::LampMetal)], Vec3d{ min.x + 0.03, block.center.y + offset - leg_half, leg_z0 },
                           Vec3d{ max.x - 0.03, block.center.y + offset + leg_half, leg_z1 }, BoxUv{ 1.0, 1.0 });
                }
            }
            break;
        }
        case kit::BlockKind::Tree: {
            const double trunk_h = max.z - min.z;
            const double trunk_r = std::min(block.half_extent.x, block.half_extent.y);
            addInstance(instance_batches, UnitShape::Cylinder, MaterialId::Bark,
                        placeScaled(Vec3d{ block.center.x, block.center.y, min.z + 0.5 * trunk_h }, Vec3d{ trunk_r, trunk_r, trunk_h }));
            const MaterialId leaf = block.variant % 2u == 0u ? MaterialId::Leaf0 : MaterialId::Leaf1;
            const float      r0 = scatter(tree_seed, 0x101u);
            const float      r1 = scatter(tree_seed, 0x202u);
            const float      r2 = scatter(tree_seed, 0x303u);
            ++tree_seed;
            const double angle = kTwoPi * static_cast<double>(r0);
            addInstance(instance_batches, UnitShape::SphereSmooth, leaf,
                        placeScaled(Vec3d{ block.center.x, block.center.y, max.z + 1.25 + 0.25 * r2 },
                                    Vec3d{ 1.95 + 0.25 * r0, 1.95 + 0.20 * r1, 1.35 + 0.12 * r1 }));
            addInstance(instance_batches, UnitShape::SphereSmooth, leaf,
                        placeScaled(Vec3d{ block.center.x + 0.95 * std::cos(angle), block.center.y + 0.95 * std::sin(angle), max.z + 0.85 },
                                    Vec3d{ 1.25, 1.20, 0.95 }));
            addInstance(instance_batches, UnitShape::SphereSmooth, leaf,
                        placeScaled(Vec3d{ block.center.x + 0.35 * std::cos(angle + 2.2), block.center.y + 0.35 * std::sin(angle + 2.2),
                                           max.z + 2.25 },
                                    Vec3d{ 1.05, 1.05, 0.85 }));
            break;
        }
        case kit::BlockKind::Lamp: {
            const Vec3d base{ block.center.x, block.center.y, min.z };
            addInstance(instance_batches, UnitShape::Cylinder, MaterialId::LampMetal,
                        placeScaled(Vec3d{ base.x, base.y, min.z + 0.14 }, Vec3d{ 0.18, 0.18, 0.28 }));
            const double shaft_h = std::max(0.2, max.z - (min.z + 0.28));
            addInstance(instance_batches, UnitShape::Cylinder, MaterialId::LampMetal,
                        placeScaled(Vec3d{ base.x, base.y, min.z + 0.28 + 0.5 * shaft_h }, Vec3d{ 0.075, 0.075, shaft_h }));
            const Vec3d globe_center{ base.x, base.y, max.z + 0.22 };
            addInstance(instance_batches, UnitShape::SphereSmooth, MaterialId::LampGlow,
                        placeScaled(globe_center, Vec3d{ 0.32, 0.32, 0.36 }));
            glow_points.push_back(GlowPoint{ Vec3f{ static_cast<float>(globe_center.x), static_cast<float>(globe_center.y), static_cast<float>(globe_center.z) },
                                             1.0f, 0.76f, 0.42f, 0.46f, 1.5f });
            break;
        }
        case kit::BlockKind::Monument: {
            const double radius = std::min(block.half_extent.x, block.half_extent.y);
            const double s      = radius / 3.0;
            const double cx     = block.center.x;
            const double cy     = block.center.y;
            const double z0     = min.z;
            MeshData&    stone  = opaque_batches[mat_index(MaterialId::MonumentStone)];
            addCylinder(stone, Vec3d{ cx, cy, z0 }, 3.0 * s, 0.55 * s, 12.0, 1.0, 40);
            addTorus(stone, Vec3d{ cx, cy, z0 + 0.55 * s }, 2.88 * s, 0.12 * s, 40, 10);
            addCylinder(opaque_batches[mat_index(MaterialId::Water)], Vec3d{ cx, cy, z0 + 0.54 * s }, 2.80 * s, 0.035 * s, 8.0, 1.0, 40);
            addCylinder(stone, Vec3d{ cx, cy, z0 + 0.55 * s }, 1.05 * s, 1.15 * s, 8.0, 2.0, 32);
            addTorus(stone, Vec3d{ cx, cy, z0 + 1.70 * s }, 1.08 * s, 0.06 * s, 32, 8);
            addCylinder(stone, Vec3d{ cx, cy, z0 + 1.70 * s }, 0.38 * s, 2.60 * s, 4.0, 4.0, 24);
            addTorus(stone, Vec3d{ cx, cy, z0 + 4.30 * s }, 0.44 * s, 0.07 * s, 24, 8);
            const Vec3d orb_center{ cx, cy, z0 + 5.05 * s };
            addSphere(opaque_batches[mat_index(MaterialId::MonumentOrb)], orb_center, Vec3d{ 0.86 * s, 0.86 * s, 0.86 * s }, 2.0, 1.0,
                      32, 16);
            glow_points.push_back(GlowPoint{ Vec3f{ static_cast<float>(orb_center.x), static_cast<float>(orb_center.y),
                                                    static_cast<float>(orb_center.z) },
                                             0.36f, 0.78f, 1.0f, 0.58f, 3.6f });

            pending_rings.push_back(PendingRing{ 1.55 * s, 0.050 * s, MaterialId::MonumentOrb, orb_center, 1.05, 0.60, 0.0 });
            pending_rings.push_back(PendingRing{ 2.10 * s, 0.040 * s, MaterialId::LampGlow, orb_center, -0.92, -0.42, 1.7 });
            break;
        }
        }
    }

    // Interior pendant fixtures hanging from the ceiling lights, plus their halos.
    const auto add_pendant = [&](const Vec3d& position, double radius) {
        addSphere(opaque_batches[mat_index(MaterialId::LampGlow)], position, Vec3d{ radius, radius, radius * 1.15 }, 1.0, 1.0, 16, 8);
        glow_points.push_back(GlowPoint{ Vec3f{ static_cast<float>(position.x), static_cast<float>(position.y), static_cast<float>(position.z) },
                                         1.0f, 0.76f, 0.42f, 0.50f, 1.15f });
    };
    add_pendant(Vec3d{ 0.0, 32.0, 2.70 }, 0.16);
    add_pendant(Vec3d{ 0.0, 31.0, 5.85 }, 0.16);
    add_pendant(Vec3d{ 10.6, 32.5, 4.65 }, 0.12);

    // Floating lantern field: scales with the stress multiplier while staying deterministic.
    const int lantern_count = std::max(0, options.stress_level) * kLanternsPerStress;
    for (int index = 0; index < lantern_count; ++index) {
        const float  a = scatter(index, 0x11u);
        const float  b = scatter(index, 0x22u);
        const float  c = scatter(index, 0x33u);
        const double angle = kTwoPi * static_cast<double>(a);
        const double radius = 5.0 + 19.0 * std::sqrt(static_cast<double>(b));
        const double height = 2.6 + 9.5 * static_cast<double>(c);
        const double size = 0.10 + 0.13 * static_cast<double>(scatter(index, 0x44u));
        const MaterialId material = scatter(index, 0x55u) > 0.72f ? MaterialId::MonumentOrb : MaterialId::LampGlow;
        addInstance(instance_batches, UnitShape::SphereTiny, material,
                    placeScaled(Vec3d{ std::cos(angle) * radius, std::sin(angle) * radius, height }, Vec3d{ size, size, size * 1.25 }));
    }

    // Build static opaque batches, one geometry per material.
    for (std::size_t index = 0; index < kMaterialCount; ++index) {
        if (opaque_batches[index].empty()) {
            continue;
        }
        const auto geometry = makeGeometry(opaque_batches[index], assets->material(static_cast<MaterialId>(index)),
                                           "gamedemo_batch_" + std::to_string(index));
        if (geometry != nullptr) {
            opaque_root->addChild(geometry);
        }
    }

    // Build static transparent batches (glass panes and balustrade panels).
    for (std::size_t index = 0; index < kMaterialCount; ++index) {
        if (transparent_batches[index].empty()) {
            continue;
        }
        const auto geometry = makeGeometry(transparent_batches[index], assets->material(static_cast<MaterialId>(index)),
                                           "gamedemo_glass_" + std::to_string(index));
        if (geometry != nullptr) {
            transparent_root->addChild(geometry);
        }
    }

    // Build instanced batches from the unit prototypes.
    const UnitMeshes units = buildUnitMeshes();
    for (InstanceBatch& batch : instance_batches) {
        const auto geometry = makeInstancedGeometry(unitMesh(units, batch.shape), assets->material(batch.material),
                                                    std::move(batch.matrices), "gamedemo_instances");
        if (geometry != nullptr) {
            opaque_root->addChild(geometry);
        }
    }

    // Build the animated halo rings (torus geometry on a transform node, updated per frame).
    for (const PendingRing& ring : pending_rings) {
        MeshData torus;
        addTorus(torus, Vec3d{ 0.0, 0.0, 0.0 }, ring.major_radius, ring.minor_radius, 48, 8);
        const auto geometry = makeGeometry(torus, assets->material(ring.material), "gamedemo_halo_ring");
        if (geometry == nullptr) {
            continue;
        }
        auto node = vn::make_shared<vn::graphics::MatrixTransform>();
        node->setName(u8"gamedemo_halo_ring");
        node->addChild(geometry);
        opaque_root->addChild(node);
        RingAnimation animation;
        animation.node = node;
        animation.center = ring.center;
        animation.tilt = ring.tilt;
        animation.speed = ring.speed;
        animation.phase = ring.phase;
        rings.push_back(std::move(animation));
    }

    // Static glow points: lamp halos, monument glow and interior pendants.
    const auto point_program = makePointSpriteProgram();
    std::vector<float> colors;
    std::vector<float> sizes;
    std::vector<Vec3f> positions;
    positions.reserve(glow_points.size());
    colors.reserve(glow_points.size() * 4u);
    sizes.reserve(glow_points.size());
    for (const GlowPoint& point : glow_points) {
        positions.push_back(point.position);
        colors.insert(colors.end(), { point.r, point.g, point.b, point.a });
        sizes.push_back(point.size);
    }
    // Fireflies: fixed colors and sizes, positions edited every frame to exercise a dynamic stream.
    const int firefly_count = kFireflyCount;
    std::vector<Vec3f> firefly_initial(static_cast<std::size_t>(firefly_count));
    firefly_base.resize(static_cast<std::size_t>(firefly_count) * 3u);
    firefly_phase.resize(static_cast<std::size_t>(firefly_count));
    std::vector<float> firefly_colors;
    std::vector<float> firefly_sizes;
    firefly_colors.reserve(static_cast<std::size_t>(firefly_count) * 4u);
    firefly_sizes.reserve(static_cast<std::size_t>(firefly_count));
    for (int index = 0; index < firefly_count; ++index) {
        const float  a = scatter(index, 0x61u);
        const float  b = scatter(index, 0x72u);
        const float  c = scatter(index, 0x83u);
        const float  d = scatter(index, 0x94u);
        const double angle = kTwoPi * static_cast<double>(a);
        const double radius = 4.0 + 18.0 * std::sqrt(static_cast<double>(b));
        const Vec3f  position{ static_cast<float>(std::cos(angle) * radius), static_cast<float>(std::sin(angle) * radius),
                               static_cast<float>(0.6 + 5.2 * static_cast<double>(c)) };
        firefly_initial[static_cast<std::size_t>(index)] = position;
        firefly_base[static_cast<std::size_t>(index) * 3u + 0u] = position.x;
        firefly_base[static_cast<std::size_t>(index) * 3u + 1u] = position.y;
        firefly_base[static_cast<std::size_t>(index) * 3u + 2u] = position.z;
        firefly_phase[static_cast<std::size_t>(index)] = d * static_cast<float>(kTwoPi);
        const bool  cool = scatter(index, 0xA5u) > 0.78f;
        const float alpha = 0.42f + 0.35f * scatter(index, 0xB6u);
        if (cool) {
            firefly_colors.insert(firefly_colors.end(), { 0.40f, 0.82f, 1.0f, alpha });
        }
        else {
            firefly_colors.insert(firefly_colors.end(), { 1.0f, 0.76f, 0.40f, alpha });
        }
        firefly_sizes.push_back(0.16f + 0.20f * scatter(index, 0xC7u));
    }
    firefly_positions = vn::graphics::packAttribute(firefly_initial);
    auto firefly_geometry = makeGlowPoints(firefly_positions, firefly_colors, firefly_sizes, assets->material(MaterialId::Particle),
                                           point_program, "gamedemo_fireflies");

    // One additive StateNode covers both point clouds: halo sprites and fireflies blend onto the picture without
    // writing depth, and stay occluded by solid geometry through the depth test.
    auto glow_state = vn::make_shared<vn::graphics::StateNode>();
    vn::graphics::BlendState additive;
    additive.enabled = true;
    additive.src = vn::graphics::BlendFactor::One;
    additive.dst = vn::graphics::BlendFactor::One;
    glow_state->setBlend(additive);
    vn::graphics::DepthState depth;
    depth.test = true;
    depth.write = false;
    glow_state->setDepth(depth);
    glow_state->addChild(firefly_geometry);
    if (!positions.empty()) {
        const auto position_buffer = vn::graphics::packAttribute(positions);
        auto       halo_geometry   = makeGlowPoints(position_buffer, colors, sizes, assets->material(MaterialId::Particle), point_program,
                                                    "gamedemo_halos");
        glow_state->addChild(halo_geometry);
    }
    transparent_root->addChild(glow_state);

    addLightRig(opaque_scene, true);
    addLightRig(transparent_scene, false);

    // Initial animation state.
    update(0.0);
}

void GameScene::Impl::update(double delta_seconds)
{
    if (delta_seconds > 0.0 && std::isfinite(delta_seconds)) {
        elapsed += std::min(delta_seconds, 0.1);
    }

    const vn::math::Vec3d spin_axis{ 0.0, 0.0, 1.0 };
    const vn::math::Vec3d tilt_axis{ 1.0, 0.0, 0.0 };
    for (RingAnimation& ring : rings) {
        if (ring.node == nullptr) {
            continue;
        }
        const double angle = ring.phase + ring.speed * elapsed;
        ring.node->setMatrix(vn::math::translate(ring.center) * vn::math::rotate(spin_axis, angle) * vn::math::rotate(tilt_axis, ring.tilt));
    }

    if (firefly_positions != nullptr && !firefly_base.empty()) {
        auto        edit = firefly_positions->edit();
        float*      data = edit.data();
        const auto  count = firefly_phase.size();
        const float time = static_cast<float>(elapsed);
        for (std::size_t index = 0; index < count; ++index) {
            const float phase = firefly_phase[index];
            data[index * 3u + 0u] = firefly_base[index * 3u + 0u] + std::sin(time * 0.55f + phase) * 0.85f;
            data[index * 3u + 1u] = firefly_base[index * 3u + 1u] + std::cos(time * 0.43f + phase * 1.3f) * 0.85f;
            data[index * 3u + 2u] = firefly_base[index * 3u + 2u] + std::sin(time * 0.77f + phase * 0.7f) * 0.38f;
        }
    }
}

GameScene::GameScene(GameSceneOptions options)
  : impl_(std::make_unique<Impl>())
{
    impl_->options = options;
}

GameScene::~GameScene() = default;

void GameScene::build(const kit::Level& level, vn::graphics::Scene& opaque_scene, vn::graphics::Scene& transparent_scene)
{
    impl_->build(level, opaque_scene, transparent_scene);
}

void GameScene::update(double delta_seconds)
{
    impl_->update(delta_seconds);
}

const vn::sptr<vn::graphics::CubeMap>& GameScene::sky() const noexcept
{
    static const vn::sptr<vn::graphics::CubeMap> empty;
    return impl_ != nullptr && impl_->assets != nullptr ? impl_->assets->sky() : empty;
}

} // namespace gamedemo
