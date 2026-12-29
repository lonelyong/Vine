/**
 * @brief The compiled-content table's refusal memory: a driver-refused pipeline is remembered per key until the
 *        key changes or its program is withdrawn.
 *
 * WHY THIS FILE EXISTS. `ContentPrograms` promises that a refused pipeline costs one `vkCreateGraphicsPipelines`
 * attempt and one report instead of retrying the same failing state every frame. A fake device table
 * pins that contract without needing a GPU or provoking a real driver refusal: the pipeline creation stub answers
 * a refusal and counts every attempt.
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <type_traits>
#include <vector>

#include <volk.h>

#include <vine/Buffer.hpp>
#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/backend_vk/internal/ContentLock.hpp>
#include <vine/backend_vk/internal/ContentPrograms.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/DrawState.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Primitive.hpp>
#include <vine/graphics/ProgramVariant.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/Topology.hpp>

using vn::sptr;
using vn::String;
using vn::backend_vk::ContentLock;
using vn::backend_vk::ContentPrograms;
using vn::graphics::Geometry;
using vn::graphics::ProgramVariant;
using vn::graphics::RenderTarget;
using vn::graphics::ShaderProgram;
using vn::graphics::ShaderStage;
using vn::graphics::ShaderStageType;
using vn::graphics::Topology;

namespace
{

/// @brief The fake driver's calls and the handle sequence handed back to the content table.
struct FakeDriver {
    std::uint32_t pipeline_attempts{ 0 };
    std::uint32_t modules_created{ 0 };
    std::uint32_t modules_destroyed{ 0 };
    std::uint64_t next_handle{ 1 };
};

FakeDriver g_fake{};

/// @brief Creates a distinct non-null handle of @p Handle's representation (pointer or integer).
template <typename Handle>
[[nodiscard]] Handle nextHandle()
{
    const std::uint64_t value = g_fake.next_handle++;
    if constexpr (std::is_pointer_v<Handle>) {
        return reinterpret_cast<Handle>(static_cast<std::uintptr_t>(value));
    }
    else {
        return static_cast<Handle>(value);
    }
}

VKAPI_ATTR VkResult VKAPI_CALL fakeCreateDescriptorSetLayout(VkDevice,
                                                             const VkDescriptorSetLayoutCreateInfo*,
                                                             const VkAllocationCallbacks*,
                                                             VkDescriptorSetLayout* const layout)
{
    *layout = nextHandle<VkDescriptorSetLayout>();
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL fakeDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout, const VkAllocationCallbacks*) {}

VKAPI_ATTR VkResult VKAPI_CALL fakeCreatePipelineLayout(VkDevice,
                                                        const VkPipelineLayoutCreateInfo*,
                                                        const VkAllocationCallbacks*,
                                                        VkPipelineLayout* const layout)
{
    *layout = nextHandle<VkPipelineLayout>();
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL fakeDestroyPipelineLayout(VkDevice, VkPipelineLayout, const VkAllocationCallbacks*) {}

VKAPI_ATTR VkResult VKAPI_CALL fakeCreatePipelineCache(VkDevice,
                                                       const VkPipelineCacheCreateInfo*,
                                                       const VkAllocationCallbacks*,
                                                       VkPipelineCache* const cache)
{
    *cache = nextHandle<VkPipelineCache>();
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL fakeDestroyPipelineCache(VkDevice, VkPipelineCache, const VkAllocationCallbacks*) {}

VKAPI_ATTR VkResult VKAPI_CALL fakeCreateShaderModule(VkDevice,
                                                      const VkShaderModuleCreateInfo*,
                                                      const VkAllocationCallbacks*,
                                                      VkShaderModule* const module)
{
    ++g_fake.modules_created;
    *module = nextHandle<VkShaderModule>();
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL fakeDestroyShaderModule(VkDevice, VkShaderModule, const VkAllocationCallbacks*)
{
    ++g_fake.modules_destroyed;
}

/// @brief Answers every pipeline creation with a driver refusal while counting the attempt.
VKAPI_ATTR VkResult VKAPI_CALL fakeCreateGraphicsPipelines(VkDevice,
                                                           VkPipelineCache,
                                                           std::uint32_t,
                                                           const VkGraphicsPipelineCreateInfo*,
                                                           const VkAllocationCallbacks*,
                                                           VkPipeline*)
{
    ++g_fake.pipeline_attempts;
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

VKAPI_ATTR void VKAPI_CALL fakeDestroyPipeline(VkDevice, VkPipeline, const VkAllocationCallbacks*) {}

/// @brief The minimal entry-point table `ContentPrograms` calls during creation, compilation and pipeline build.
[[nodiscard]] VolkDeviceTable fakeDeviceTable()
{
    VolkDeviceTable table{};
    table.vkCreateDescriptorSetLayout = &fakeCreateDescriptorSetLayout;
    table.vkDestroyDescriptorSetLayout = &fakeDestroyDescriptorSetLayout;
    table.vkCreatePipelineLayout       = &fakeCreatePipelineLayout;
    table.vkDestroyPipelineLayout      = &fakeDestroyPipelineLayout;
    table.vkCreatePipelineCache        = &fakeCreatePipelineCache;
    table.vkDestroyPipelineCache       = &fakeDestroyPipelineCache;
    table.vkCreateShaderModule         = &fakeCreateShaderModule;
    table.vkDestroyShaderModule        = &fakeDestroyShaderModule;
    table.vkCreateGraphicsPipelines    = &fakeCreateGraphicsPipelines;
    table.vkDestroyPipeline            = &fakeDestroyPipeline;
    return table;
}

/// @brief Builds a two-stage program whose stages glslang compiles to valid SPIR-V.
[[nodiscard]] sptr<ShaderProgram> makeProgram()
{
    constexpr const char8_t* kVertex = u8R"(
#version 450
layout(location = 0) in vec3 in_position;

void main()
{
    gl_Position = vec4(in_position, 1.0);
}
)";
    constexpr const char8_t* kFragment = u8R"(
#version 450
layout(location = 0) out vec4 out_color;

void main()
{
    out_color = vec4(1.0);
}
)";
    auto program = vn::make_shared<ShaderProgram>();
    program->setName(String(u8"vk_refused_pipeline_program"));
    program->addStage(ShaderStage{ ShaderStageType::Vertex, String(kVertex), String(u8"main") });
    program->addStage(ShaderStage{ ShaderStageType::Fragment, String(kFragment), String(u8"main") });
    return program;
}

/// @brief Builds a geometry with one triangle so a content pipeline key has its vertex layout.
[[nodiscard]] sptr<Geometry> makeGeometry()
{
    auto geometry = vn::make_shared<Geometry>();
    geometry->setPositions(vn::make_shared<vn::Buffer<float>>(std::vector<float>{ 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F }));
    geometry->bumpRevision();
    return geometry;
}

/// @brief The one colour shape both pipeline keys state.
[[nodiscard]] vn::backend_vk::RenderPassCompatibility compatibility()
{
    vn::backend_vk::RenderPassCompatibility shape;
    shape.color_formats.push_back(RenderTarget::ColorFormat::RGBA8);
    return shape;
}

} // namespace

TEST(VkContentProgramsTest, TheVertexLayoutRecipeCarriesGeometryChannelsAndInstanceColumns)
{
    // ONE DERIVATION FOR THE FRAME-HEAD MEMO AND THE PERSISTENT PIPELINE KEY: every non-empty geometry channel in
    // binding order, then the four instance-matrix columns when the draw reads an instance stream; refilling clears
    // the reusable key in place.
    const sptr<const vn::graphics::GeometryDescription> description = makeGeometry()->description();
    ASSERT_NE(description, nullptr);

    vn::backend_vk::VertexLayoutKey layout;
    vn::backend_vk::fillVertexLayout(*description, false, layout);
    ASSERT_EQ(layout.attributes.size(), 1U);
    EXPECT_EQ(layout.attributes.front().location, 0U);
    EXPECT_EQ(layout.attributes.front().components, 3U);

    vn::backend_vk::fillVertexLayout(*description, true, layout);
    ASSERT_EQ(layout.attributes.size(), 1U + vn::graphics::kInstanceMatrixColumns);
    const std::uint32_t first_instance =
        vn::graphics::attributeLocation(vn::graphics::VertexAttribute::InstanceModel);
    for (std::uint32_t column = 0; column < vn::graphics::kInstanceMatrixColumns; ++column) {
        EXPECT_EQ(layout.attributes[1U + column].location, first_instance + column);
        EXPECT_EQ(layout.attributes[1U + column].components, 4U);
    }

    vn::backend_vk::fillVertexLayout(*description, false, layout);
    EXPECT_EQ(layout.attributes.size(), 1U) << "a refilled layout kept the previous instance columns";
}

TEST(VkContentProgramsTest, ADriverRefusedPipelineIsRememberedOncePerKey)
{
    // `buildPipeline` returned null on a driver refusal without remembering it, so a pipeline key the
    // driver kept refusing reached `vkCreateGraphicsPipelines` again on every frame that drew it. The refusal is
    // now stored per key (failure + sentence), answered without a driver call on the next lookup, and cleared when
    // the program is withdrawn. A full-screen key is a separate key and pays its own single attempt.
    g_fake = {};
    VolkDeviceTable table = fakeDeviceTable();
    const VkDevice device = nextHandle<VkDevice>();

    const sptr<ShaderProgram> program = makeProgram();
    const sptr<const vn::graphics::ShaderProgramDescription> description = program->description();
    ASSERT_NE(description, nullptr);
    const sptr<const vn::graphics::GeometryDescription> geometry_description = makeGeometry()->description();
    ASSERT_NE(geometry_description, nullptr);
    vn::backend_vk::VertexLayoutKey layout;
    vn::backend_vk::fillVertexLayout(*geometry_description, false, layout);

    ContentLock                      content_lock;
    const ContentLock::Lock          held = content_lock.lock();
    ContentPrograms                  programs;
    ASSERT_TRUE(programs.create(table, device, vn::backend_vk::DeviceFacts{}, {}, held));

    String                               why;
    const ContentPrograms::ProgramEntry* entry = programs.ensureProgram(description, ProgramVariant{}, why, held);
    ASSERT_NE(entry, nullptr) << "the fake shader module creation did not let the valid program compile";
    EXPECT_EQ(g_fake.modules_created, 2U);

    auto failed = [&](const vn::backend_vk::RenderPassCompatibility& shape,
                      ContentPrograms::PipelineFailure&             failure,
                      String&                                       sentence,
                      const ContentPrograms::ProgramEntry&          fragment) {
        return programs.ensureContentPipeline(fragment,
                                              description->ref(),
                                              layout,
                                              ProgramVariant{},
                                              shape,
                                              Topology::Triangles,
                                              sentence,
                                              failure,
                                              held);
    };

    ContentPrograms::PipelineFailure first_failure{ ContentPrograms::PipelineFailure::StageMissing };
    String                           first_why;
    EXPECT_EQ(failed(compatibility(), first_failure, first_why, *entry), nullptr);
    EXPECT_EQ(first_failure, ContentPrograms::PipelineFailure::DriverRefused);
    EXPECT_FALSE(first_why.empty());
    EXPECT_EQ(g_fake.pipeline_attempts, 1U);

    ContentPrograms::PipelineFailure second_failure{ ContentPrograms::PipelineFailure::StageMissing };
    String                           second_why;
    EXPECT_EQ(failed(compatibility(), second_failure, second_why, *entry), nullptr);
    EXPECT_EQ(second_failure, ContentPrograms::PipelineFailure::DriverRefused);
    EXPECT_EQ(second_why, first_why) << "a remembered refusal changed its sentence";
    EXPECT_EQ(g_fake.pipeline_attempts, 1U) << "the same refused pipeline key reached vkCreateGraphicsPipelines twice";
    EXPECT_EQ(programs.pipelinesCreated(held), 0U);

    // THE FULL-SCREEN PATH IS A DIFFERENT KEY: it reaches the driver once and is remembered on its own.
    String                                 vertex_why;
    const ContentPrograms::ProgramEntry*   vertex = programs.ensureProgram(programs.fullscreenVertex(), ProgramVariant{}, vertex_why, held);
    ASSERT_NE(vertex, nullptr);
    ContentPrograms::PipelineFailure       fullscreen_failure{ ContentPrograms::PipelineFailure::StageMissing };
    String                                 fullscreen_why;
    EXPECT_EQ(programs.ensureFullscreenPipeline(*entry, description->ref(), *vertex, compatibility(), fullscreen_why, fullscreen_failure, held), nullptr);
    EXPECT_EQ(fullscreen_failure, ContentPrograms::PipelineFailure::DriverRefused);
    EXPECT_FALSE(fullscreen_why.empty());
    EXPECT_EQ(g_fake.pipeline_attempts, 2U);

    // A content call with an empty layout leaves a different active-attribute mask in the shared key scratch. The
    // full-screen key has no vertex input and must not inherit that mask: the second full-screen lookup must hit the
    // failure remembered above instead of paying another driver call.
    vn::backend_vk::VertexLayoutKey empty_layout;
    ContentPrograms::PipelineFailure layout_failure{ ContentPrograms::PipelineFailure::StageMissing };
    String                           layout_why;
    EXPECT_EQ(programs.ensureContentPipeline(*entry,
                                             description->ref(),
                                             empty_layout,
                                             ProgramVariant{},
                                             compatibility(),
                                             Topology::Triangles,
                                             layout_why,
                                             layout_failure,
                                             held),
              nullptr);
    EXPECT_EQ(layout_failure, ContentPrograms::PipelineFailure::DriverRefused);
    EXPECT_EQ(g_fake.pipeline_attempts, 3U);

    ContentPrograms::PipelineFailure fullscreen_again_failure{ ContentPrograms::PipelineFailure::StageMissing };
    String                           fullscreen_again_why;
    EXPECT_EQ(programs.ensureFullscreenPipeline(*entry, description->ref(), *vertex, compatibility(), fullscreen_again_why, fullscreen_again_failure, held), nullptr);
    EXPECT_EQ(fullscreen_again_failure, ContentPrograms::PipelineFailure::DriverRefused);
    EXPECT_EQ(fullscreen_again_why, fullscreen_why);
    EXPECT_EQ(g_fake.pipeline_attempts, 3U) << "the remembered full-screen refusal reached the driver again";

    // WITHDRAWING THE PROGRAM CLEARS EVERY REFUSAL KEYED TO IT: a fresh ensure compiles and tries the driver once more.
    EXPECT_EQ(programs.releaseProgram(description, held), 1U);
    EXPECT_EQ(g_fake.modules_destroyed, 2U) << "withdrawing the program left its shader modules alive";

    String                               recompiled_why;
    const ContentPrograms::ProgramEntry* recompiled = programs.ensureProgram(description, ProgramVariant{}, recompiled_why, held);
    ASSERT_NE(recompiled, nullptr);
    ContentPrograms::PipelineFailure retry_failure{ ContentPrograms::PipelineFailure::StageMissing };
    String                           retry_why;
    EXPECT_EQ(failed(compatibility(), retry_failure, retry_why, *recompiled), nullptr);
    EXPECT_EQ(retry_failure, ContentPrograms::PipelineFailure::DriverRefused);
    EXPECT_EQ(g_fake.pipeline_attempts, 4U) << "a withdrawn program kept its refused pipeline key";

    programs.destroy();
}

TEST(VkContentProgramsTest, AFailedCompileAndAMissingStageKeepTheirReason)
{
    // A remembered failed compile used to answer null without writing `why`, so every later frame reported the generic
    // "could not be compiled" instead of the glslang / stage-list cause. The row keeps its sentence now. A pipeline
    // whose program is missing a stage is likewise remembered per key as StageMissing, with its exact sentence.
    g_fake                 = {};
    VolkDeviceTable table  = fakeDeviceTable();
    const VkDevice  device = nextHandle<VkDevice>();

    ContentLock             content_lock;
    const ContentLock::Lock held = content_lock.lock();
    ContentPrograms         programs;
    ASSERT_TRUE(programs.create(table, device, vn::backend_vk::DeviceFacts{}, {}, held));

    auto compute_only = vn::make_shared<ShaderProgram>();
    compute_only->setName(String(u8"vk_compute_only_program"));
    compute_only->addStage(ShaderStage{ ShaderStageType::Compute, String(u8"#version 450\nvoid main() {}\n"), String(u8"main") });
    const sptr<const vn::graphics::ShaderProgramDescription> compute_description = compute_only->description();
    ASSERT_NE(compute_description, nullptr);

    String first_why;
    EXPECT_EQ(programs.ensureProgram(compute_description, ProgramVariant{}, first_why, held), nullptr);
    ASSERT_FALSE(first_why.empty());
    String second_why;
    EXPECT_EQ(programs.ensureProgram(compute_description, ProgramVariant{}, second_why, held), nullptr);
    EXPECT_EQ(second_why, first_why) << "a remembered failed compile lost its reason";
    EXPECT_EQ(g_fake.modules_created, 0U) << "a refused compile created a shader module";

    auto fragment_only = vn::make_shared<ShaderProgram>();
    fragment_only->setName(String(u8"vk_fragment_only_program"));
    fragment_only->addStage(ShaderStage{ ShaderStageType::Fragment,
                                         String(u8R"(#version 450
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(1.0); }
)"),
                                         String(u8"main") });
    const sptr<const vn::graphics::ShaderProgramDescription> fragment_description = fragment_only->description();
    ASSERT_NE(fragment_description, nullptr);

    String                               fragment_why;
    const ContentPrograms::ProgramEntry* fragment = programs.ensureProgram(fragment_description, ProgramVariant{}, fragment_why, held);
    ASSERT_NE(fragment, nullptr) << fragment_why.as_std_str();

    const sptr<const vn::graphics::GeometryDescription> geometry = makeGeometry()->description();
    ASSERT_NE(geometry, nullptr);
    vn::backend_vk::VertexLayoutKey layout;
    vn::backend_vk::fillVertexLayout(*geometry, false, layout);

    ContentPrograms::PipelineFailure first_failure{ ContentPrograms::PipelineFailure::DriverRefused };
    String                           first_pipeline_why;
    EXPECT_EQ(programs.ensureContentPipeline(*fragment,
                                             fragment_description->ref(),
                                             layout,
                                             ProgramVariant{},
                                             compatibility(),
                                             Topology::Triangles,
                                             first_pipeline_why,
                                             first_failure,
                                             held),
              nullptr);
    EXPECT_EQ(first_failure, ContentPrograms::PipelineFailure::StageMissing);
    EXPECT_FALSE(first_pipeline_why.empty());

    ContentPrograms::PipelineFailure second_failure{ ContentPrograms::PipelineFailure::DriverRefused };
    String                           second_pipeline_why;
    EXPECT_EQ(programs.ensureContentPipeline(*fragment,
                                             fragment_description->ref(),
                                             layout,
                                             ProgramVariant{},
                                             compatibility(),
                                             Topology::Triangles,
                                             second_pipeline_why,
                                             second_failure,
                                             held),
              nullptr);
    EXPECT_EQ(second_failure, ContentPrograms::PipelineFailure::StageMissing);
    EXPECT_EQ(second_pipeline_why, first_pipeline_why);
    EXPECT_EQ(g_fake.pipeline_attempts, 0U) << "a missing stage must never reach the driver";

    programs.destroy();
}
