/**
 * @brief M10: the engine's DEFERRED G-buffer frame, drawn by the hand-written Vulkan backend.
 *
 * WHAT THE TWO CASES PIN, and why each is a different question:
 *   - THE WHOLE FRAME: one scene pass writes the canonical four-attachment G-buffer (RGBA16F x4 + D24) through
 *     `ChainPresets::defaultGbufferGeometryProgram()`, and one FULL-SCREEN pass shades it through
 *     `ChainPresets::defaultDeferredLightProgram()` - sampling the G-buffer's four colour attachments at set 0
 *     bindings 0..3 and the light block at set 0 binding 6. The centre of the result must be LIT, which is the only
 *     thing that tells "the deferred chain ran" apart from "two targets were cleared".
 *   - EVERY ATTACHMENT WAS WRITTEN: the lighting program reads attachment 3's alpha as its write mask, so a G-buffer
 *     that only filled attachment 0 shades as background. The four copies below are the demo's own declarations -
 *     `fullscreenCopyProgram(n)` over the same source target - and the assertions are on what they land. Attachment 2 is
 *     copied through its ALPHA channel (`FullscreenCopyChannels::Alpha`), because that attachment's rgb is emission (zero
 *     for this material) while its alpha is the occlusion factor the G-buffer writer stores - the write evidence.
 *
 * THE SCENE IS STATED IN CLIP SPACE on purpose (identity camera, identity model): every number below is then the
 * value the hardware sees, with no camera derivation in the way. The triangle sits at clip z = 0.5 because the pass
 * policy TESTS depth and this backend is reverse-Z (the far plane is 0, which is what depth is cleared to).
 *
 * The device cases skip on a machine with no Vulkan device, like every device case in this repository.
 */

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/Color.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/Device.hpp>
#include <vine/backend_vk/internal/MemoryAllocator.hpp>
#include <vine/graphics/BuiltinShaders.hpp>
#include <vine/graphics/Texture.hpp>
#include <vine/imaging/Image.hpp>
#include <vine/imaging/PixelFormat.hpp>
#include <vine/graphics/CameraSnapshot.hpp>
#include <vine/graphics/ChainPresets.hpp>
#include <vine/graphics/DepthPolicy.hpp>
#include <vine/graphics/DrawItem.hpp>
#include <vine/graphics/FrameDescription.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/ImageInput.hpp>
#include <vine/graphics/Light.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/RenderBackendRegistry.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/StateResolution.hpp>
#include <vine/math/Matrix4x4.hpp>

#include "PlanTestSupport.hpp"

using vn::Colorf;
using vn::sptr;
using vn::String;
using vn::graphics::AttachmentPolicy;
using vn::graphics::CameraSnapshot;
using vn::graphics::ColorReadback;
using vn::graphics::DepthPolicy;
using vn::graphics::DepthReadback;
using vn::graphics::DeviceDesc;
using vn::graphics::DevicePresentation;
using vn::graphics::DrawItem;
using vn::graphics::DrawKind;
using vn::graphics::DrawPacket;
using vn::graphics::FrameDescription;
using vn::graphics::Geometry;
using vn::graphics::ImageSource;
using vn::graphics::LightType;
using vn::graphics::LightValue;
using vn::graphics::Material;
using vn::graphics::PassDraw;
using vn::graphics::PresentOutcome;
using vn::graphics::Primitive;
using vn::graphics::ReadbackStatus;
using vn::graphics::RenderBackendRegistry;
using vn::graphics::RenderTarget;
using vn::graphics::Sampler;
using vn::graphics::ShaderProgram;
using vn::graphics::Topology;

namespace
{

constexpr int kTargetSize = 64;

/**
 * @brief The camera both passes draw through: identities, so clip space IS the picture.
 */
CameraSnapshot identityCamera()
{
    CameraSnapshot camera;
    camera.present    = true;
    camera.view       = vn::math::Mat4d{};
    camera.projection = vn::math::Mat4d{};
    camera.eye        = vn::math::Vec3d(0.0, 0.0, 0.0);
    return camera;
}

/**
 * @brief A triangle in clip space at depth 0.5, with the view-space normal the G-buffer writer stores.
 *
 * The z is 0.5 and not 0: the backend renders reverse-Z (the far plane is 0, which is what a depth buffer is cleared
 * to) and the default pass policy TESTS depth, so a fragment at the far plane would fail every comparison.
 */
[[nodiscard]] sptr<Geometry> makeTriangle()
{
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::vector<float>{
        -0.75F, -0.75F, 0.5F, // bottom left
        0.75F,  -0.75F, 0.5F, // bottom right
        0.0F,   0.75F,  0.5F, // top
    }));
    // The G-buffer's normal attachment carries the VIEW normal, so the geometry owes the vertex stage location 1.
    geometry->setNormals(vn::make_shared<vn::Buffer<float>>(std::vector<float>{
        0.0F, 0.0F, 1.0F,
        0.0F, 0.0F, 1.0F,
        0.0F, 0.0F, 1.0F,
    }));
    geometry->bumpRevision();
    return geometry;
}

/**
 * @brief The material the G-buffer projects: the engine's default surface, so the factors are the block's defaults.
 */
[[nodiscard]] sptr<Material> makeMaterial()
{
    auto material = vn::make_shared<Material>();
    material->setBaseColor(Colorf(0.8F, 0.8F, 0.8F, 1.0F));
    // The defaults state metallic 0, roughness 0.5 and occlusion 1 - the three values the lighting pass reads back out
    // of attachments 1 and 2, so they are stated here instead of being left to a second set of defaults.
    material->setMetallic(0.0F);
    material->setRoughness(0.5F);
    material->setOcclusion(1.0F);
    return material;
}

/**
 * @brief The 64x64 RGBA8 + D24 target the lit picture (and each copy) is read from.
 */
[[nodiscard]] sptr<RenderTarget> makeColorTarget()
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(String(u8"vk_deferred_result"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D24);
    target->setSize(kTargetSize, kTargetSize);
    return target;
}

/**
 * @brief What both cases share: the targets, the drawable and the SDK's three programs.
 */
struct Scene {
    sptr<RenderTarget>  gbuffer;         // The canonical four-attachment G-buffer (ChainPresets).
    sptr<RenderTarget>  result;          // The lit composite that is read back.
    sptr<Geometry>      geometry;        // The one drawable.
    sptr<Material>      material;        // Its surface.
    sptr<ShaderProgram> gbuffer_program; // defaultGbufferGeometryProgram().
    sptr<ShaderProgram> light_program;   // defaultDeferredLightProgram().
};

/**
 * @brief Builds the scene.
 */
Scene makeScene()
{
    Scene scene;
    scene.gbuffer         = vn::graphics::defaultGbufferTarget(kTargetSize, kTargetSize);
    scene.result          = makeColorTarget();
    scene.geometry        = makeTriangle();
    scene.material        = makeMaterial();
    scene.gbuffer_program = vn::graphics::defaultGbufferGeometryProgram();
    scene.light_program   = vn::graphics::defaultDeferredLightProgram();
    return scene;
}

/**
 * @brief One scene draw packet: the triangle through the G-buffer program, shaded with the scene's material.
 */
DrawPacket gbufferDraw(const Scene& scene)
{
    DrawItem command(scene.geometry, nullptr, vn::math::Mat4d{});
    command.program              = scene.gbuffer_program;
    command.program_description  = scene.gbuffer_program->description();
    command.material             = scene.material;
    command.material_description = scene.material->description();

    auto commands = std::make_shared<std::vector<DrawItem>>();
    commands->push_back(std::move(command));

    DrawPacket draw;
    draw.kind     = DrawKind::Scene;
    draw.view.camera   = identityCamera();
    draw.commands = std::move(commands);
    return draw;
}

/**
 * @brief The G-buffer pass: the scene draw into the canonical target, every attachment cleared.
 *
 * The clear states attachment 0's colour only and leaves `extra_colors` EMPTY on purpose: attachments 1..3 are then
 * cleared to transparent black, which is the G-buffer's own "nothing was drawn here" (attachment 3's alpha is the
 * lighting program's write mask, so the default is part of the contract rather than an omission).
 */
FrameDescription::Pass gbufferEntry(const Scene& scene)
{
    FrameDescription::Pass entry;
    entry.pass  = vn::test::framePassForTest();
    entry.order = 0;

    PassDraw pass;
    pass.target        = scene.gbuffer.get();
    pass.attachment_policy              = AttachmentPolicy{};
    pass.attachment_policy->color       = Colorf(0.0F, 0.0F, 0.0F, 0.0F);
    pass.attachment_policy->clear_depth = true;
    pass.state.depth   = DepthPolicy::TestAndWrite;
    pass.packets.push_back(gbufferDraw(scene));

    entry.draw = std::move(pass);
    return entry;
}

/**
 * @brief The one ambient light the lighting call announces (the analytic fill the deferred program multiplies by).
 */
LightValue ambientLight()
{
    LightValue light;
    light.enabled   = true;
    light.type      = LightType::Ambient;
    light.color     = Colorf(1.0F, 1.0F, 1.0F, 1.0F);
    light.intensity = 1.0F;
    return light;
}

/**
 * @brief The frame: the G-buffer pass, then the deferred lighting pass that samples it.
 *
 * The lighting pass DECLARES the G-buffer as an input (`FrameDescription::Pass::inputs`) and names it as the full-screen
 * draw's source - the two halves of one statement, and the one this backend reads the sampled attachments from.
 */
FrameDescription deferredFrame(const Scene& scene)
{
    FrameDescription frame;
    frame.passes.push_back(gbufferEntry(scene));

    FrameDescription::Pass entry;
    entry.pass  = vn::test::framePassForTest();
    entry.order = 1;
    entry.inputs.push_back(ImageSource::producedTarget(scene.gbuffer.get()));

    PassDraw pass;
    pass.target       = scene.result.get();
    pass.attachment_policy        = AttachmentPolicy{};
    pass.attachment_policy->color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    // The destination carries depth, and a full-screen triangle sits at the far plane: the pass states that it draws
    // OVER what the target holds, which is the same policy the SDK's own lighting pass states by having no depth.
    pass.state.depth = DepthPolicy::Disabled;

    DrawPacket draw;
    draw.kind                 = DrawKind::Fullscreen;
    draw.view.camera               = identityCamera();
    draw.source               = scene.gbuffer.get();
    draw.program_description  = scene.light_program->description();
    draw.light_values         = vn::graphics::LightSet::create({ ambientLight() });
    pass.packets.push_back(std::move(draw));

    entry.draw = std::move(pass);
    frame.passes.push_back(std::move(entry));
    return frame;
}

/**
 * @brief A frame with ONE pass that clears @p destination and copies one attachment of @p source into it.
 */
FrameDescription copyFrame(RenderTarget* source, RenderTarget* destination, const sptr<ShaderProgram>& program)
{
    FrameDescription frame;

    FrameDescription::Pass entry;
    entry.pass  = vn::test::framePassForTest();
    entry.order = 0;
    entry.inputs.push_back(ImageSource::producedTarget(source));

    PassDraw pass;
    pass.target       = destination;
    pass.attachment_policy        = AttachmentPolicy{};
    pass.attachment_policy->color = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    pass.state.depth  = DepthPolicy::Disabled;

    DrawPacket draw;
    draw.kind                = DrawKind::Fullscreen;
    draw.view.camera              = identityCamera();
    draw.source              = source;
    draw.program_description = program->description();
    pass.packets.push_back(std::move(draw));

    entry.draw = std::move(pass);
    frame.passes.push_back(std::move(entry));
    return frame;
}

/**
 * @brief The RGBA8 pixel at (@p x, @p y) of a packed readback.
 */
std::array<int, 4> pixelAt(const std::vector<std::uint8_t>& pixels, int x, int y)
{
    const std::size_t index = (static_cast<std::size_t>(y) * kTargetSize + static_cast<std::size_t>(x)) * 4U;
    return { pixels[index + 0U], pixels[index + 1U], pixels[index + 2U], pixels[index + 3U] };
}

/**
 * @brief The packed byte a linear colour component writes (one UNORM step of rounding is allowed by the caller).
 */
int byteOf(float value)
{
    return static_cast<int>(value * 255.0F + 0.5F);
}

/// @brief A position-only vertex stage: the smallest scene stage a frame can draw with when the assertion is about
///        DEPTH, not about shading (the content ABI's push is the camera pair every scene stage reads).
constexpr const char8_t* kPlainVertexStage = u8R"(
#version 450
layout(location = 0) in vec3 in_position;

layout(push_constant) uniform PushConstants
{
    mat4 projection;
    mat4 modelView;
} vn_pc;

void main()
{
    gl_Position = vn_pc.projection * vn_pc.modelView * vec4(in_position, 1.0);
}
)";

/// @brief The matching fragment stage: writes the same colour the pass clears to, so only DEPTH differs in the source.
constexpr const char8_t* kPlainFragmentStage = u8R"(
#version 450
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(0.0, 0.0, 0.0, 1.0); }
)";

/**
 * @brief A positions-only triangle in clip space at depth 0.5 (the near half under reverse-Z, so a TestAndWrite pass accepts it against the cleared far
 *   plane - see makeTriangle).
 */
[[nodiscard]] sptr<Geometry> makePlainTriangle()
{
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::vector<float>{
        -0.75F, -0.75F, 0.5F,
        0.75F,  -0.75F, 0.5F,
        0.0F,   0.75F,  0.5F,
    }));
    std::vector<std::uint32_t> indices{ 0U, 1U, 2U };
    Primitive                  primitive;
    primitive.topology = Topology::Triangles;
    primitive.indices  = Primitive::IndexSpan::whole(vn::make_shared<vn::Buffer<std::uint32_t>>(std::move(indices)));
    geometry->clearPrimitives();
    geometry->addPrimitive(primitive);
    geometry->bumpRevision();
    return geometry;
}

/**
 * @brief The 64x64 RGBA8 target with NO depth attachment: its picture set is its one colour attachment, so the first binding after it is the first free
 *   slot a full-screen import can take.
 */
[[nodiscard]] sptr<RenderTarget> makeColorOnlyTarget()
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(String(u8"vk_deferred_color_only_source"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->setSize(kTargetSize, kTargetSize);
    return target;
}

/**
 * @brief The 64x64 RGBA8 + D32F target the depth picture is read from (D32F is the depth format a readback decodes).
 */
[[nodiscard]] sptr<RenderTarget> makeDepthSourceTarget()
{
    auto target = vn::make_shared<RenderTarget>();
    target->setName(String(u8"vk_deferred_depth_source"));
    target->attachColor(RenderTarget::ColorFormat::RGBA8);
    target->attachDepth(RenderTarget::DepthFormat::D32F);
    target->setSize(kTargetSize, kTargetSize);
    return target;
}

/**
 * @brief A 1x1 RGBA8 texture whose texel is opaque GREEN: a colour neither the clear (black), the 1x1 stand-in (white) nor a depth sample (red only) can
 *   produce, so "the import was bound" is one byte-exact claim.
 */
[[nodiscard]] sptr<vn::graphics::Texture2D> makeImportedTexture()
{
    auto image = vn::make_shared<vn::imaging::Image>(1, 1, vn::imaging::PixelFormat::Rgba8Unorm);
    const std::span<std::byte> texel = image->mipData(0);
    texel[0]                         = std::byte{ 0 };
    texel[1]                         = std::byte{ 255 };
    texel[2]                         = std::byte{ 0 };
    texel[3]                         = std::byte{ 255 };

    auto texture = vn::make_shared<vn::graphics::Texture2D>(1, 1, vn::imaging::PixelFormat::Rgba8Unorm);
    texture->setImage(image);
    return texture;
}

/**
 * @brief The scene pass that BUILDS a full-screen source: it clears the target and draws one depth-writing triangle into it (a target no pass has drawn
 *   into has no picture set to sample).
 */
FrameDescription::Pass writerEntry(RenderTarget* source)
{
    auto program = vn::make_shared<ShaderProgram>();
    program->setName(u8"vk_deferred_plain_program");
    program->addStage(vn::graphics::ShaderStage{ vn::graphics::ShaderStageType::Vertex, String(kPlainVertexStage), String(u8"main") });
    program->addStage(vn::graphics::ShaderStage{ vn::graphics::ShaderStageType::Fragment, String(kPlainFragmentStage), String(u8"main") });

    DrawItem command(makePlainTriangle(), nullptr, vn::math::Mat4d{});
    command.program             = program;
    command.program_description = program->description();
    auto commands               = std::make_shared<std::vector<DrawItem>>();
    commands->push_back(std::move(command));

    DrawPacket scene_draw;
    scene_draw.kind        = DrawKind::Scene;
    scene_draw.view.camera = identityCamera();
    scene_draw.commands    = std::move(commands);

    FrameDescription::Pass writer;
    writer.pass  = vn::test::framePassForTest();
    writer.order = 0;

    PassDraw write_pass;
    write_pass.target            = source;
    write_pass.attachment_policy = AttachmentPolicy{};
    write_pass.attachment_policy->color       = Colorf(0.0F, 0.0F, 0.0F, 1.0F);
    write_pass.attachment_policy->clear_depth = true;
    write_pass.state.depth       = DepthPolicy::TestAndWrite;
    write_pass.packets.push_back(std::move(scene_draw));
    writer.draw = std::move(write_pass);
    return writer;
}

/**
 * @brief ONE full-screen pass copying a sampler binding of @p source into @p destination, with @p texture DECLARED as an imported input - the resolved
 *   form `ImageInput::byTexture` becomes for a frame.
 */
FrameDescription::Pass importCopyPass(RenderTarget*                       source,
                                                    RenderTarget*                       destination,
                                                    const sptr<ShaderProgram>& program,
                                                    const sptr<const vn::graphics::Texture>& texture,
                                                    std::optional<Sampler>              sampler = {})
{
    FrameDescription::Pass copy = copyFrame(source, destination, program).passes.front();
    copy.inputs.push_back(ImageSource::imported(texture, std::move(sampler)));
    return copy;
}

/**
 * @brief A 2x2 RGBA8 texture whose texel 0 is RED and whose other three are GREEN: sampling it OUTSIDE [0, 1] distinguishes the declared address mode
 *   (ClampToEdge reads an edge texel) from the backend's default (Repeat wraps to texel 0).
 */
[[nodiscard]] sptr<vn::graphics::Texture2D> makeEdgeTexture()
{
    auto image = vn::make_shared<vn::imaging::Image>(2, 2, vn::imaging::PixelFormat::Rgba8Unorm);
    const std::span<std::byte> texels = image->mipData(0);
    constexpr std::array<std::array<int, 4>, 4> kTexels{ { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 255, 0, 255 }, { 0, 255, 0, 255 } } };
    for (std::size_t texel = 0; texel < kTexels.size(); ++texel) {
        for (std::size_t channel = 0; channel < 4U; ++channel) {
            texels[texel * 4U + channel] = std::byte{ static_cast<std::uint8_t>(kTexels[texel][channel]) };
        }
    }
    auto texture = vn::make_shared<vn::graphics::Texture2D>(2, 2, vn::imaging::PixelFormat::Rgba8Unorm);
    texture->setImage(image);
    return texture;
}

/// @brief A full-screen fragment stage sampling binding 1 OUTSIDE [0, 1]: what it reads is the declared address mode.
constexpr const char8_t* kEdgeSampleFragmentStage = u8R"(
#version 450
layout(binding = 1) uniform sampler2D vn_import_map;
layout(location = 0) out vec4 out_color;
void main() { out_color = texture(vn_import_map, vec2(1.25, 1.25)); }
)";

/**
 * @brief One frame that writes DEPTH into @p source and then copies one sampler binding of it into @p destination.
 *
 * The pass spells the rasterisation facts a depth write needs (a TestAndWrite policy and a clear), and the copy is
 * the SDK's own plain-copy program with the binding stated in its text - the full-screen ABI's "binding N reads the
 * source's attachment N".
 */
FrameDescription depthCopyFrame(RenderTarget* source, RenderTarget* destination, int binding)
{
    FrameDescription frame;
    frame.passes.push_back(writerEntry(source));
    frame.passes.push_back(copyFrame(source, destination, vn::graphics::fullscreenCopyProgram(binding)).passes.front());
    return frame;
}

} // namespace

TEST(VkDeferredTest, TheDeferredFrameLightsTheGbuffer)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    Scene scene = makeScene();
    ASSERT_NE(scene.gbuffer_program, nullptr) << "the SDK ships the G-buffer geometry program";
    ASSERT_NE(scene.light_program, nullptr) << "the SDK ships the deferred lighting program";
    ASSERT_EQ(scene.gbuffer->colorCount(), 4) << "the canonical G-buffer is four colour attachments (see defaultGbufferTarget)";

    // WHAT THE DRIVER SAYS DURING THE FRAME: the MRT pass, the four RGBA16F attachments and the source transition the
    // full-screen draw needs are legal-or-not facts rather than picture facts, and this is the only instrument for them.
    std::vector<vn::graphics::RenderDiagnostic> driver_messages;
    backend->setDiagnosticSink([&driver_messages](const vn::graphics::RenderDiagnostic& diagnostic) {
        driver_messages.push_back(diagnostic);
    });

    const PresentOutcome outcome = backend->executeFrame(deferredFrame(scene), nullptr);
    EXPECT_EQ(outcome, PresentOutcome::Skipped) << "a device with no window presents nothing; a target is not a surface";

    const ColorReadback read = backend->readColorImage(scene.result, 0);
    ASSERT_TRUE(read.ok()) << "readback refused: " << static_cast<int>(read.status);
    const std::vector<std::uint8_t>& pixels = read.values;
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kTargetSize * kTargetSize) * 4U);

    const std::array<int, 4> centre = pixelAt(pixels, kTargetSize / 2, kTargetSize / 2);
    const std::array<int, 4> clear{ 0, 0, 0, 255 };
    std::printf("[vk-deferred] result centre r=%d g=%d b=%d a=%d (clear %d,%d,%d,%d)\n",
                centre[0],
                centre[1],
                centre[2],
                centre[3],
                clear[0],
                clear[1],
                clear[2],
                clear[3]);

    // THE PIXEL INSIDE THE TRIANGLE IS THE LIT SURFACE: the G-buffer stored the material and the lighting pass
    // multiplied it by the ambient term, so a zero here means the full-screen draw never read the G-buffer.
    EXPECT_GT(centre[0] + centre[1] + centre[2], 0)
        << "the centre of the lit composite is black: the deferred lighting pass did not shade the G-buffer";
    EXPECT_NE(centre, clear) << "the lit centre is the clear colour, so the picture is indistinguishable from an empty target";
    EXPECT_EQ(centre[3], 255) << "the lighting pass writes an opaque composite";

    // THE FRAME'S SHAPE: two pass scopes, and one draw packet each (the G-buffer pass and the lighting pass).
    ASSERT_TRUE(backend->frameReport().counters.has_value());
    EXPECT_EQ(backend->frameReport().counters->passes, 2U);
    EXPECT_EQ(backend->frameReport().counters->draw_packets, 2U);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::CompileFailed), 0U)
        << "the SDK's G-buffer and deferred lighting programs have to compile on this backend";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U)
        << "a draw packet of the deferred chain was skipped";
    for (const vn::graphics::RenderDiagnostic& message : driver_messages) {
        EXPECT_NE(message.severity, vn::graphics::DiagnosticSeverity::Error)
            << "the driver rejected an object of the deferred frame: "
            << std::string(reinterpret_cast<const char*>(message.message.data()), message.message.size());
    }

    backend->shutdown();
}

TEST(VkDeferredTest, ABackgroundPixelKeepsTheLightingPassesClearColour)
{
    // The picture's empty colour has ONE owner - the lighting pass' clear. A pixel the G-buffer marks as
    // background keeps that colour (the lighting program writes nothing there), which is the same declaration the
    // forward path's background answers from. Before the fix the shader wrote a literal vec3(0.06) whatever the pass
    // declared, so switching the shading path changed the background along with the shading.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    Scene scene = makeScene();
    const auto background_of = [&backend, &scene](FrameDescription frame) {
        const PresentOutcome outcome = backend->executeFrame(std::move(frame), nullptr);
        EXPECT_EQ(outcome, PresentOutcome::Skipped) << "a device with no window presents nothing";
        const ColorReadback read = backend->readColorImage(scene.result, 0);
        EXPECT_TRUE(read.ok());
        // The top-left corner: outside the triangle, so no geometry wrote it.
        return pixelAt(read.values, 0, 0);
    };

    // The fixture's lighting pass states opaque black, and the background must BE that (it used to read the 0.06 grey
    // the shader wrote instead).
    EXPECT_EQ(background_of(deferredFrame(scene)), (std::array<int, 4>{ 0, 0, 0, 255 }))
        << "the background is not the clear the pass declared";

    // A stated colour reaches the picture, which is what makes the lighting pass' declaration the owner.
    FrameDescription tinted = deferredFrame(scene);
    ASSERT_EQ(tinted.passes.size(), 2U);
    ASSERT_TRUE(tinted.passes[1].draw.has_value());
    ASSERT_TRUE(tinted.passes[1].draw->attachment_policy.has_value());
    tinted.passes[1].draw->attachment_policy->color = Colorf(0.2F, 0.4F, 0.6F, 1.0F);
    const std::array<int, 4> corner = background_of(std::move(tinted));
    EXPECT_NEAR(corner[0], byteOf(0.2F), 1) << "the stated clear's red";
    EXPECT_NEAR(corner[1], byteOf(0.4F), 1) << "the stated clear's green";
    EXPECT_NEAR(corner[2], byteOf(0.6F), 1) << "the stated clear's blue";
    EXPECT_EQ(corner[3], 255);

    backend->shutdown();
}

TEST(VkDeferredTest, TheDeferredFrameIsDrawnAgainAfterItsGbufferWasSampled)
{
    // THE ROUND TRIP THE APPLICATION RUNS EVERY FRAME, and the colour half of the rule the shadow map pins for depth:
    // frame 1 writes the G-buffer and the lighting pass SAMPLES its four colour pictures, so those pictures are in
    // `SHADER_READ_ONLY_OPTIMAL` when frame 2's geometry pass begins - that pass must transition each of them back, or
    // `VUID-vkCmdBeginRendering-pRenderingInfo-09588` lands at submit. The sample count is the second axis: on a
    // MULTISAMPLED G-buffer the images the geometry pass writes are the SAMPLE BUFFERS, which nothing sampled, while
    // the pictures the lighting pass sampled are separate images - one record per image is what keeps the two answers
    // (and their two barriers) apart.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    std::vector<vn::graphics::RenderDiagnostic> driver_messages;
    backend->setDiagnosticSink([&driver_messages](const vn::graphics::RenderDiagnostic& diagnostic) {
        driver_messages.push_back(diagnostic);
    });

    const std::uint32_t                max_samples = backend->capabilities().limits.max_samples;
    std::vector<std::uint32_t>         counts{ 1U };
    if (max_samples > 1U) {
        counts.push_back(max_samples < 4U ? max_samples : 4U);
    }

    for (const std::uint32_t samples : counts) {
        Scene scene = makeScene();
        ASSERT_NE(scene.gbuffer_program, nullptr);
        ASSERT_NE(scene.light_program, nullptr);
        scene.gbuffer->setSamples(samples);

        const PresentOutcome first_outcome = backend->executeFrame(deferredFrame(scene), nullptr);
        EXPECT_EQ(first_outcome, PresentOutcome::Skipped) << "a target is not a surface";
        const ColorReadback first = backend->readColorImage(scene.result, 0);
        ASSERT_TRUE(first.ok()) << samples << " samples: the first frame's readback was refused: " << static_cast<int>(first.status);

        // THE SECOND FRAME IS THE ONE THAT HAS TO STATE WHERE THE SAMPLED PICTURES ARE.
        (void)backend->executeFrame(deferredFrame(scene), nullptr);
        const ColorReadback second = backend->readColorImage(scene.result, 0);
        ASSERT_TRUE(second.ok()) << samples << " samples: the second frame's readback was refused: " << static_cast<int>(second.status);

        ASSERT_EQ(second.values.size(), first.values.size());
        EXPECT_EQ(second.values, first.values) << samples
                                               << " samples: the second frame shaded a different composite than the first - the "
                                                  "G-buffer's pictures were not transitioned back to the attachment layout";
        // THE PIXEL IS STILL LIT, so the equality above cannot pass by both frames being empty.
        const std::array<int, 4> centre = pixelAt(second.values, kTargetSize / 2, kTargetSize / 2);
        EXPECT_GT(centre[0] + centre[1] + centre[2], 0)
            << samples << " samples: the second frame's centre is black - the geometry pass did not write the G-buffer";
        EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U)
            << samples << " samples: a draw packet of the second frame was skipped";
    }

    for (const vn::graphics::RenderDiagnostic& message : driver_messages) {
        EXPECT_NE(message.severity, vn::graphics::DiagnosticSeverity::Error)
            << "the driver rejected an object of the repeated deferred frame: "
            << std::string(reinterpret_cast<const char*>(message.message.data()), message.message.size());
    }

    backend->shutdown();
}

TEST(VkDeferredTest, EveryGbufferAttachmentWasWritten)
{
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    Scene scene = makeScene();
    ASSERT_NE(scene.gbuffer_program, nullptr);
    ASSERT_EQ(scene.gbuffer->colorCount(), 4);

    // THE G-BUFFER, ONCE: a frame of its own so the four copies below sample what ONE geometry pass wrote.
    FrameDescription gbuffer_frame;
    gbuffer_frame.passes.push_back(gbufferEntry(scene));
    (void)backend->executeFrame(gbuffer_frame, nullptr);

    std::array<std::array<int, 4>, 4> copies{};
    for (int attachment = 0; attachment < 4; ++attachment) {
        const sptr<RenderTarget> destination = makeColorTarget();
        // Attachment 2 is copied through its ALPHA: its rgb is emission (zero for this material), its alpha is the
        // occlusion factor the G-buffer writer stores, so the alpha is that row's write evidence.
        const sptr<ShaderProgram> copy = vn::graphics::fullscreenCopyProgram(
            attachment,
            attachment == 2 ? vn::graphics::FullscreenCopyChannels::Alpha : vn::graphics::FullscreenCopyChannels::All);
        ASSERT_NE(copy, nullptr) << "the SDK ships the full-screen copy program";

        (void)backend->executeFrame(copyFrame(scene.gbuffer.get(), destination.get(), copy), nullptr);

        const ColorReadback read = backend->readColorImage(destination, 0);
        ASSERT_TRUE(read.ok()) << "the copy of attachment " << attachment << " must read back";
        ASSERT_EQ(read.values.size(), static_cast<std::size_t>(kTargetSize * kTargetSize) * 4U);

        copies[static_cast<std::size_t>(attachment)] = pixelAt(read.values, kTargetSize / 2, kTargetSize / 2);
        std::printf("[vk-deferred] gbuffer attachment %d copy: r=%d g=%d b=%d a=%d\n",
                    attachment,
                    copies[static_cast<std::size_t>(attachment)][0],
                    copies[static_cast<std::size_t>(attachment)][1],
                    copies[static_cast<std::size_t>(attachment)][2],
                    copies[static_cast<std::size_t>(attachment)][3]);
    }

    for (int attachment = 0; attachment < 4; ++attachment) {
        const std::array<int, 4>& pixel = copies[static_cast<std::size_t>(attachment)];
        // Attachment 2's copy carries the occlusion factor in ALL three channels (the alpha variant writes vec3(a)),
        // so "written" is a red channel above the midpoint; the other three carry their stored data directly.
        const bool written = attachment == 2 ? pixel[0] > 128
                                             : (pixel[0] != 0 || pixel[1] != 0 || pixel[2] != 0 || pixel[3] != 0);
        EXPECT_TRUE(written) << "attachment " << attachment
                             << " copied its clear value: the geometry pass did not write that G-buffer attachment";
    }
    // The attachment INDEX really moved something: a binding pinned at 0 would make every copy the base colour.
    EXPECT_NE(copies[1], copies[0])
        << "the normal attachment and the base-colour attachment read the same pixel: the copy did not follow the index";

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::CompileFailed), 0U)
        << "the four full-screen copy programs have to compile on this backend";
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U)
        << "a copy of a G-buffer attachment was skipped";

    backend->shutdown();
}

TEST(VkDeferredTest, AFullscreenProgramReadsTheSourceDepthAtTheBindingAfterItsColours)
{
    // THE DEPTH HALF OF THE FULL-SCREEN ABI (graphics-rendering.md F14; ContentAbi.hpp's kFullscreenSamplerBindings;
    // ImageSource's "every colour attachment, plus its depth while that one is sampleable"): a produced target's
    // picture set is its colour attachments AND its sampleable depth, and the depth occupies the binding right after
    // the colours - so a ONE-COLOUR source answers its depth at binding 1. Until 2026-11-28 that binding was filled
    // with the 1x1 white stand-in and nothing said so: a depth preview, an SSAO or a fog pass shaded against a
    // constant while every counter read healthy.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    // WHAT THE DRIVER SAYS DURING THE FRAME: a picture bound while it is in another layout is legal-or-not fact, not a
    // picture fact - the validation layer is the instrument for it (see DeviceCore::reportDriverMessage), and the frame
    // this case states must be legal.
    std::vector<vn::graphics::RenderDiagnostic> driver_messages;
    backend->setDiagnosticSink([&driver_messages](const vn::graphics::RenderDiagnostic& diagnostic) {
        driver_messages.push_back(diagnostic);
    });

    sptr<RenderTarget> source      = makeDepthSourceTarget();
    sptr<RenderTarget> destination = makeColorTarget();

    for (int frame_index = 0; frame_index < 2; ++frame_index) {
        // THE SECOND FRAME IS HALF THE RULE: the first one left the source's depth picture in SHADER_READ_ONLY (it was
        // sampled), so the second frame's geometry pass has to state where the picture comes back to - the same round
        // trip the colour pictures pin in TheDeferredFrameIsDrawnAgainAfterItsGbufferWasSampled, for the depth record.
        const PresentOutcome outcome = backend->executeFrame(depthCopyFrame(source.get(), destination.get(), 1), nullptr);
        EXPECT_EQ(outcome, PresentOutcome::Skipped) << "a target is not a surface";

        const DepthReadback depth = backend->readDepthImage(source);
        ASSERT_TRUE(depth.ok()) << "frame " << frame_index << ": the depth readback was refused: " << static_cast<int>(depth.status);
        ASSERT_EQ(depth.values.size(), static_cast<std::size_t>(kTargetSize * kTargetSize));
        const float centre_depth =
            depth.values[static_cast<std::size_t>((kTargetSize / 2) * kTargetSize + (kTargetSize / 2))];
        // Reverse-Z: the clip z = 0.5 the triangle states becomes device depth (1 - 0.5) / 2 = 0.25, and the uncovered
        // corner keeps the cleared far plane (0). The threshold only says "the triangle wrote SOMETHING", so a
        // conversion change does not turn this into a different assertion.
        EXPECT_GT(centre_depth, 0.2F) << "frame " << frame_index << ": the triangle inside the source wrote no depth";

        const ColorReadback copy = backend->readColorImage(destination, 0);
        ASSERT_TRUE(copy.ok()) << "frame " << frame_index << ": the copy's readback was refused: " << static_cast<int>(copy.status);
        ASSERT_EQ(copy.values.size(), static_cast<std::size_t>(kTargetSize * kTargetSize) * 4U);

        const std::array<int, 4> centre = pixelAt(copy.values, kTargetSize / 2, kTargetSize / 2);
        const std::array<int, 4> corner = pixelAt(copy.values, 2, 2);
        std::printf("[vk-depth-slot] frame %d: source depth centre %.4f -> copy r=%d g=%d b=%d a=%d, corner r=%d g=%d b=%d a=%d\n",
                    frame_index,
                    static_cast<double>(centre_depth),
                    centre[0],
                    centre[1],
                    centre[2],
                    centre[3],
                    corner[0],
                    corner[1],
                    corner[2],
                    corner[3]);

        // THE COPIED TEXEL IS THE DEPTH PICTURE'S: sampling a depth image with a plain sampler answers (depth, 0, 0, 1),
        // so the red channel states the value the readback above reports and the other two are zero. The stand-in
        // would answer (255, 255, 255, 255), which is what this failed with before the slot was bound.
        EXPECT_LE(std::abs(centre[0] - byteOf(centre_depth)), 1)
            << "frame " << frame_index << ": binding 1 did not read the source's depth picture";
        EXPECT_EQ(centre[1], 0) << "frame " << frame_index << ": a depth sample answers zero in green";
        EXPECT_EQ(centre[2], 0) << "frame " << frame_index << ": a depth sample answers zero in blue";
        EXPECT_EQ(centre[3], 255) << "frame " << frame_index << ": a depth sample answers one in alpha";
        // AND THE BINDING FOLLOWS THE IMAGE, not a constant: the corner the triangle never covered holds the pass'
        // depth clear (the reverse-Z far plane, 0).
        EXPECT_EQ(corner[0] + corner[1] + corner[2], 0)
            << "frame " << frame_index << ": the depth binding did not follow the picture (the uncovered corner reads "
            << corner[0] << ", " << corner[1] << ", " << corner[2] << ")";

        EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::CompileFailed), 0U)
            << "the plain scene program and the SDK's copy program have to compile on this backend";
        EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U)
            << "a draw of the depth-copy frame was skipped";
    }

    // AND THE SLOT IS "AFTER THE COLOURS", not a fixed binding: the canonical FOUR-colour G-buffer answers its depth at
    // binding 4 (its depth is written by the same triangle, so the copied texel carries a depth rather than the white
    // stand-in). A backend that hard-coded the slot would pass one of the two blocks and fail the other.
    {
        Scene gbuffer_scene = makeScene();
        ASSERT_NE(gbuffer_scene.gbuffer_program, nullptr) << "the SDK ships the G-buffer geometry program";
        FrameDescription frame;
        frame.passes.push_back(gbufferEntry(gbuffer_scene));
        FrameDescription copy = copyFrame(gbuffer_scene.gbuffer.get(), destination.get(), vn::graphics::fullscreenCopyProgram(4));
        frame.passes.push_back(std::move(copy.passes.front()));
        (void)backend->executeFrame(frame, nullptr);

        const ColorReadback copy_read = backend->readColorImage(destination, 0);
        ASSERT_TRUE(copy_read.ok()) << "the four-colour source's copy readback was refused: " << static_cast<int>(copy_read.status);
        const std::array<int, 4> centre = pixelAt(copy_read.values, kTargetSize / 2, kTargetSize / 2);
        std::printf("[vk-depth-slot] four-colour source: binding 4 copy r=%d g=%d b=%d a=%d\n",
                    centre[0],
                    centre[1],
                    centre[2],
                    centre[3]);
        EXPECT_GT(centre[0], 0) << "the four-colour source's depth picture was not bound at binding 4";
        EXPECT_EQ(centre[1] + centre[2], 0) << "a depth sample answers zero outside the red channel";
        EXPECT_EQ(centre[3], 255) << "a depth sample answers one in alpha";
    }

    for (const vn::graphics::RenderDiagnostic& message : driver_messages) {
        EXPECT_NE(message.severity, vn::graphics::DiagnosticSeverity::Error)
            << "the driver rejected an object of the depth-copy frame: "
            << std::string(reinterpret_cast<const char*>(message.message.data()), message.message.size());
    }

    backend->shutdown();
}

TEST(VkDeferredTest, AFullscreenProgramReadsItsImportedTextureAfterTheSourcePictures)
{
    // THE IMPORT HALF OF THE FULL-SCREEN ABI (graphics-rendering.md F14; FullscreenPass::resolveInputTextures;
    // ImageSource's imported note): a full-screen pass' declared imported textures take the sampler bindings that
    // follow its source's picture set - the source's colour attachments 0..C-1 and its sampleable depth picture at C -
    // in declaration order. Until 2026-11-28 every one of those bindings was the 1x1 white stand-in whatever the
    // declaration said: a LUT, a noise or a mask texture sampled white while every counter read healthy.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    // EVERY REPORT THE DEVICE MAKES, in one list: block C asserts on the CODE of the one this round adds, and the
    // tail asserts the driver accepted every object of the happy blocks.
    std::vector<vn::graphics::RenderDiagnostic> messages;
    backend->setDiagnosticSink([&messages](const vn::graphics::RenderDiagnostic& diagnostic) {
        messages.push_back(diagnostic);
    });

    sptr<vn::graphics::Texture2D> texture = makeImportedTexture();
    ASSERT_TRUE(texture->isComplete()) << "a 1x1 texel with pixels is a complete texture";
    sptr<RenderTarget> destination = makeColorTarget();

    // BLOCK A - A COLOUR-ONLY SOURCE (C = 1, no depth attachment): the import takes binding 1, the first binding after
    // the source's colour attachment. The pass states nothing else, so the picture is the import's texel and nothing
    // a clear, the stand-in or a depth sample could answer.
    {
        sptr<RenderTarget> source = makeColorOnlyTarget();
        FrameDescription            frame;
        frame.passes.push_back(writerEntry(source.get()));
        frame.passes.push_back(importCopyPass(source.get(), destination.get(), vn::graphics::fullscreenCopyProgram(1), texture));
        ASSERT_EQ(backend->executeFrame(frame, nullptr), PresentOutcome::Skipped) << "a target is not a surface";

        const ColorReadback read = backend->readColorImage(destination, 0);
        ASSERT_TRUE(read.ok()) << "block A: the readback was refused: " << static_cast<int>(read.status);
        ASSERT_EQ(read.values.size(), static_cast<std::size_t>(kTargetSize * kTargetSize) * 4U);
        const std::array<int, 4> centre = pixelAt(read.values, kTargetSize / 2, kTargetSize / 2);
        std::printf("[vk-import-slot] one colour, no depth: binding 1 -> r=%d g=%d b=%d a=%d\n",
                    centre[0],
                    centre[1],
                    centre[2],
                    centre[3]);
        EXPECT_EQ(centre[0], 0) << "binding 1 did not read the imported texture (its blue is zero)";
        EXPECT_EQ(centre[1], 255) << "binding 1 did not read the imported texture (the stand-in answers 255,255,255,255)";
        EXPECT_EQ(centre[2], 0) << "binding 1 did not read the imported texture (its green leaves blue at zero)";
        EXPECT_EQ(centre[3], 255) << "the imported texel is opaque";
    }

    // BLOCK B - THE SAME IMPORT BEHIND A DEPTH PICTURE: this source attaches a D32F depth, its picture takes binding 1
    // (the rule block A and the depth case pin), so the import moves to binding 2. A backend that pinned the import
    // at a constant binding would pass one of the two blocks and fail the other.
    {
        sptr<RenderTarget> source = makeDepthSourceTarget();
        FrameDescription            frame;
        frame.passes.push_back(writerEntry(source.get()));
        frame.passes.push_back(importCopyPass(source.get(), destination.get(), vn::graphics::fullscreenCopyProgram(2), texture));
        ASSERT_EQ(backend->executeFrame(frame, nullptr), PresentOutcome::Skipped);

        const ColorReadback read = backend->readColorImage(destination, 0);
        ASSERT_TRUE(read.ok()) << "block B: the readback was refused: " << static_cast<int>(read.status);
        const std::array<int, 4> centre = pixelAt(read.values, kTargetSize / 2, kTargetSize / 2);
        std::printf("[vk-import-slot] one colour + depth: binding 2 -> r=%d g=%d b=%d a=%d\n",
                    centre[0],
                    centre[1],
                    centre[2],
                    centre[3]);
        EXPECT_EQ(centre[0], 0) << "binding 2 did not read the imported texture (its blue is zero)";
        EXPECT_EQ(centre[1], 255) << "binding 2 did not read the imported texture: the depth slot's stand-in or the depth picture was bound instead";
        EXPECT_EQ(centre[2], 0);
        EXPECT_EQ(centre[3], 255);
    }

    // BLOCK D - THE DECLARED SAMPLER BELONGS TO THE INPUT (graphics-rendering.md F12): the same 2x2 texture sampled at
    // (1.25, 1.25) reads an EDGE texel with the declared ClampToEdge and wraps to texel 0 (red) with the backend's
    // default (Repeat) - so the declaration's sampler state has to reach the sampler the import binds with.
    {
        sptr<RenderTarget>          source = makeColorOnlyTarget();
        sptr<vn::graphics::Texture2D> edge   = makeEdgeTexture();
        ASSERT_TRUE(edge->isComplete());
        Sampler clamp;
        clamp.min_filter  = Sampler::Filter::Nearest;
        clamp.mag_filter  = Sampler::Filter::Nearest;
        clamp.mipmap_mode = Sampler::MipmapMode::Nearest;
        clamp.address_u   = Sampler::AddressMode::ClampToEdge;
        clamp.address_v   = Sampler::AddressMode::ClampToEdge;

        auto program = vn::make_shared<ShaderProgram>();
        program->setName(u8"vk_import_edge_program");
        program->addStage(vn::graphics::ShaderStage{ vn::graphics::ShaderStageType::Fragment, String(kEdgeSampleFragmentStage), String(u8"main") });

        FrameDescription frame;
        frame.passes.push_back(writerEntry(source.get()));
        frame.passes.push_back(importCopyPass(source.get(), destination.get(), program, edge, clamp));
        ASSERT_EQ(backend->executeFrame(frame, nullptr), PresentOutcome::Skipped);

        const ColorReadback read = backend->readColorImage(destination, 0);
        ASSERT_TRUE(read.ok()) << "block D: the readback was refused: " << static_cast<int>(read.status);
        const std::array<int, 4> centre = pixelAt(read.values, kTargetSize / 2, kTargetSize / 2);
        std::printf("[vk-import-slot] declared ClampToEdge at uv 1.25 -> r=%d g=%d b=%d a=%d\n",
                    centre[0],
                    centre[1],
                    centre[2],
                    centre[3]);
        EXPECT_EQ(centre[0], 0) << "the declared ClampToEdge was not used: the sample wrapped to texel 0 (red)";
        EXPECT_EQ(centre[1], 255) << "the edge texel is green";
        EXPECT_EQ(centre[2], 0);
        EXPECT_EQ(centre[3], 255);
    }

    // BLOCK C - NO ROOM: the canonical G-buffer fills all five bindings with its four colours and its depth, so a
    // declared import has no binding at all. The draw still runs (its program reads attachment 0) and the import that
    // could not be bound is REPORTED instead of vanishing.
    {
        Scene scene = makeScene();
        FrameDescription frame;
        frame.passes.push_back(gbufferEntry(scene));
        frame.passes.push_back(importCopyPass(scene.gbuffer.get(), destination.get(), vn::graphics::fullscreenCopyProgram(0), texture));

        messages.clear();
        ASSERT_EQ(backend->executeFrame(frame, nullptr), PresentOutcome::Skipped);
        const ColorReadback read = backend->readColorImage(destination, 0);
        EXPECT_TRUE(read.ok()) << "block C: a declared import without a slot must not skip the draw that could run";

        int reported = 0;
        for (const vn::graphics::RenderDiagnostic& message : messages) {
            if (message.code == u8"vk.content.screen_import_skipped") {
                ++reported;
            }
        }
        EXPECT_EQ(reported, 1) << "an import the span has no room for has to be reported once, not dropped silently";
    }

    for (const vn::graphics::RenderDiagnostic& message : messages) {
        EXPECT_NE(message.severity, vn::graphics::DiagnosticSeverity::Error)
            << "the driver rejected an object of the import-copy frames: "
            << std::string(reinterpret_cast<const char*>(message.message.data()), message.message.size());
    }

    backend->shutdown();
}

TEST(VkDeferredTest, ASingleSampledUnreadDepthIsNotBoundToTheFullscreenAbi)
{
    // A single-sampled depth declared unread (`setDepthPromotion(false)`) still names the image the pass writes, but
    // it is not a sampleable picture: the full-screen source must leave its depth binding on the 1x1 white stand-in
    // rather than sampling the depth attachment the host declared unread (graphics-rendering.md F14).
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    sptr<RenderTarget> source      = makeDepthSourceTarget();
    sptr<RenderTarget> destination = makeColorTarget();
    source->setDepthPromotion(false);

    ASSERT_EQ(backend->executeFrame(depthCopyFrame(source.get(), destination.get(), 1), nullptr), PresentOutcome::Skipped);

    const ColorReadback read = backend->readColorImage(destination, 0);
    ASSERT_TRUE(read.ok()) << "the copy readback was refused: " << static_cast<int>(read.status);
    const std::array<int, 4> centre = pixelAt(read.values, kTargetSize / 2, kTargetSize / 2);
    EXPECT_EQ(centre[0], 255) << "binding 1 did not read the white stand-in: the unread depth was bound";
    EXPECT_EQ(centre[1], 255);
    EXPECT_EQ(centre[2], 255);
    EXPECT_EQ(centre[3], 255);
    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::ContentSkipped), 0U);

    backend->shutdown();
}

TEST(VkDeferredTest, ADepthPromotionChangeAfterTheBuildRebuildsThePicture)
{
    // `RenderTarget::setDepthPromotion` is a build input: turning the source's depth unread after a frame must rebuild
    // the target's record so the full-screen source stops binding its depth picture. `planTarget` used to compare
    // the shape alone, so the change was ignored and the full-screen sample kept reading the depth image.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }

    sptr<RenderTarget> source      = makeDepthSourceTarget();
    sptr<RenderTarget> destination = makeColorTarget();

    const auto centre_of = [&](const char* what) {
        const ColorReadback read = backend->readColorImage(destination, 0);
        EXPECT_TRUE(read.ok()) << what << ": the copy readback was refused: " << static_cast<int>(read.status);
        return pixelAt(read.values, kTargetSize / 2, kTargetSize / 2);
    };

    // DRAWN WITH THE DEFAULT DECLARATION: the source's depth is a sampleable picture, so binding 1 reads it (red
    // channel nonzero, green/blue zero, alpha one).
    ASSERT_EQ(backend->executeFrame(depthCopyFrame(source.get(), destination.get(), 1), nullptr), PresentOutcome::Skipped);
    const std::array<int, 4> bound = centre_of("promoted build");
    EXPECT_GT(bound[0], 0) << "the promoted depth picture was not bound";
    EXPECT_EQ(bound[1], 0);
    EXPECT_EQ(bound[2], 0);
    EXPECT_EQ(bound[3], 255);

    // NOW DECLARE IT UNREAD AFTER THE BUILD: the target must rebuild and the full-screen source must leave binding 1 on
    // the 1x1 white stand-in instead of the depth picture.
    source->setDepthPromotion(false);
    ASSERT_EQ(backend->executeFrame(depthCopyFrame(source.get(), destination.get(), 1), nullptr), PresentOutcome::Skipped);
    const std::array<int, 4> unread = centre_of("unread rebuild");
    EXPECT_EQ(unread, (std::array<int, 4>{ 255, 255, 255, 255 }))
        << "the promotion change was not rebuilt: the unread depth was still bound";

    // AND BACK: promoting it again rebuilds once more and restores the depth binding.
    source->setDepthPromotion(true);
    ASSERT_EQ(backend->executeFrame(depthCopyFrame(source.get(), destination.get(), 1), nullptr), PresentOutcome::Skipped);
    const std::array<int, 4> restored = centre_of("re-promoted rebuild");
    EXPECT_GT(restored[0], 0) << "the depth picture was not bound again after promotion returned";
    EXPECT_EQ(restored[1], 0);
    EXPECT_EQ(restored[2], 0);
    EXPECT_EQ(restored[3], 255);

    EXPECT_EQ(backend->diagnosticCount(vn::graphics::DiagnosticCategory::InitFailed), 0U);
    backend->shutdown();
}

TEST(VkDeferredTest, AFullscreenSourceWithMoreColoursThanTheAbiIsRefused)
{
    // The full-screen ABI offers `kFullscreenSamplerBindings` sampler bindings. A source with more colour attachments
    // than that cannot be represented; the recorder must refuse it by its own cause instead of silently truncating the
    // source or misreporting an imported texture that was never declared.
    auto backend = RenderBackendRegistry::instance().create(u8"vk", DeviceDesc{ DevicePresentation::None, nullptr });
    ASSERT_NE(backend, nullptr);
    if (!backend->initialize()) {
        GTEST_SKIP() << "this machine has no Vulkan device the backend can come up on";
    }
    if (backend->capabilities().limits.max_color_attachments < 6U) {
        GTEST_SKIP() << "this device cannot attach six colour targets";
    }

    sptr<RenderTarget> source = vn::make_shared<RenderTarget>();
    source->setName(String(u8"vk_six_colour_source"));
    for (int attachment = 0; attachment < 6; ++attachment) {
        source->attachColor(RenderTarget::ColorFormat::RGBA8);
    }
    source->setSize(kTargetSize, kTargetSize);
    sptr<RenderTarget> destination = makeColorTarget();

    // WARM-UP THE WRITER ALONE: the source has to be built (and the writer's geometry/pipeline resident) before the
    // allocation witness can isolate the full-screen head's stand-ins and imports.
    backend->setRenderTarget(source.get());
    backend->setRenderTarget(destination.get());
    FrameDescription writer_only;
    writer_only.passes.push_back(writerEntry(source.get()));
    ASSERT_EQ(backend->executeFrame(writer_only, nullptr), PresentOutcome::Skipped);

    auto* const device = dynamic_cast<vn::backend_vk::Device*>(backend.get());
    ASSERT_NE(device, nullptr);

    std::vector<vn::graphics::RenderDiagnostic> messages;
    backend->setDiagnosticSink([&messages](const vn::graphics::RenderDiagnostic& diagnostic) { messages.push_back(diagnostic); });

    FrameDescription frame;
    frame.passes.push_back(copyFrame(source.get(), destination.get(), vn::graphics::fullscreenCopyProgram(0)).passes.front());
    const vn::backend_vk::MemoryStats before = device->memoryStats();
    ASSERT_EQ(backend->executeFrame(frame, nullptr), PresentOutcome::Skipped);
    const vn::backend_vk::MemoryStats after = device->memoryStats();
    EXPECT_EQ(after.allocations, before.allocations)
        << "the over-wide full-screen source resolved frame stand-ins before the recorder refused it";

    int too_wide       = 0;
    int import_skipped = 0;
    for (const vn::graphics::RenderDiagnostic& message : messages) {
        if (message.code == u8"vk.content.screen_source_too_wide") {
            ++too_wide;
        }
        if (message.code == u8"vk.content.screen_import_skipped") {
            ++import_skipped;
        }
        EXPECT_NE(message.severity, vn::graphics::DiagnosticSeverity::Error)
            << "the driver rejected an object of the over-wide source frame: "
            << std::string(reinterpret_cast<const char*>(message.message.data()), message.message.size());
    }
    EXPECT_EQ(too_wide, 1) << "the over-wide source has to be reported with its own cause";
    EXPECT_EQ(import_skipped, 0) << "no imported texture was declared, so no import cause may be reported";

    backend->shutdown();
}
