// The shell's display commands: a shading mode is a base capability of any view with a 3D area, not a feature of one
// document type.
//
// The cases go through the REAL command manager (`executeCommandAndWait`), because that is what the command layer is
// for: the declaration is evaluated before the body, the target travels with the execution, and the body asks the
// view for its 3D area. Local document managers keep the cases independent of whatever else the process loaded; the
// 3D view itself is meshstudio's (header-only), used here only as "a view that has an area".

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <utility>

#include <QWidget>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/command_export.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RenderControl.hpp>
#include <vine/appfw/gui/Viewer.hpp>
#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/ShadingPath.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "MeshDocument.hpp"
#include "MeshDocumentOpeners.hpp"
#include "MeshRenderView.hpp"
#include "TestMeshData.hpp"
#include "commands/ShadingModeCommands.hpp"

// The commands are declared with VN_DECLARE_COMMAND, whose registrars queue into the calling MODULE's queue. A plugin
// gets that queue from VN_DECLARE_PLUGIN; this executable compiles the shell's command sources, so it is the module
// and defines the queue. The cases still register the commands explicitly into their own manager: the queue is only
// flushed by a module's plugin registration entry point, which an executable never calls.
VN_DEFINE_MODULE_COMMAND_QUEUE()

namespace
{

constexpr const char8_t* kMeshType = meshstudio::MeshDocument::kTypeId;

bool registerModelType(vn::appfw::DocumentManager& documents)
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = kMeshType;
    return documents.registerType(registration);
}

bool registerModelOpener(vn::appfw::DocumentManager& documents)
{
    return documents.registerOpener<meshstudio::kit::MeshDocumentPayload>({
      .type_id = kMeshType,
      .open    = [](const meshstudio::kit::MeshDocumentPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          return meshstudio::openMeshDocumentPayload(payload);
      },
    });
}

vn::appfw::Document* openModel(vn::appfw::DocumentManager& documents, vn::String name, vn::sptr<vn::models::TriangleMesh> mesh)
{
    meshstudio::kit::MeshDocumentPayload payload;
    payload.display_name = name;
    payload.model        = meshstudio::singleMeshModel(name, std::move(mesh));

    vn::appfw::Document* document = documents.open(&payload);
    if (document != nullptr) {
        documents.setCurrent(document);
    }
    return document;
}

/**
 * @brief A document whose view has NO 3D area: the type is deliberately not "mesh", and the view is a plain DocumentView.
 */
class PlainDocument : public vn::appfw::Document {
  public:
    vn::String typeId() const override
    {
        return u8"plain";
    }

    vn::String title() const override
    {
        return u8"plain document";
    }

    bool isDirty() const override
    {
        return false;
    }
};

/**
 * @brief A view that presents but derives no `gui::View3D`: the cast is how the command learns there is no area.
 */
class PlainView : public vn::appfw::gui::DocumentView {
  public:
    explicit PlainView(PlainDocument& document)
      : DocumentView(document, new QWidget())
    {}

    vn::appfw::gui::UIElement* content() override
    {
        return this;
    }

    void activate() override {}
};

} // namespace

TEST(AppShellDisplayTest, AShadingCommandDeclaresPresenceOnly)
{
    // The declaration the manager evaluates and the CLI prints: a presentation target, and nothing about the
    // document. The type guard meshstudio had is gone with the move - shading belongs to the view.
    const vn::appfw::CommandRequirements requirements = vn::app_shell::SetShadingWireframeCommand().requirements();
    EXPECT_TRUE(requirements.needs_view);
    EXPECT_FALSE(requirements.needs_document);
    EXPECT_TRUE(requirements.document_types.empty()) << "shading is not tied to a document type";
    EXPECT_EQ(requirements.host_capabilities, vn::appfw::HostCapability::None);
}

TEST(AppShellDisplayTest, AShadingCommandDrivesTheTargetViews3DArea)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    // Open and show a model: the host shows it, the view activates, and it becomes the window's current view.
    ASSERT_NE(openModel(documents, u8"cube", meshstudio::makeBoxMesh()), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    auto*      control = view->renderControl();
    ASSERT_NE(control, nullptr);
    const auto scene_view = control->view();
    ASSERT_NE(scene_view, nullptr);
    ASSERT_NE(scene_view->chain(), nullptr) << "a shown view has its default chain";

    // The command finds what to change through the target the dispatch resolved (the target is the view, and the view
    // answers which area it has - nothing is published into the window).
    ASSERT_EQ(vn::appfw::gui::MainWindow::current(), &window);
    ASSERT_EQ(vn::appfw::gui::targetView(vn::appfw::gui::resolveCommandTarget(&window)), view);

    // A manager of this case's own: the command's contract must not depend on what the process loaded.
    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingLitCommand>(vn::String(vn::app_shell::kShadingModeLitCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingFlatCommand>(vn::String(vn::app_shell::kShadingModeFlatCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingUnlitCommand>(vn::String(vn::app_shell::kShadingModeUnlitCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingNormalsCommand>(vn::String(vn::app_shell::kShadingModeNormalsCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingWireframeCommand>(vn::String(vn::app_shell::kShadingModeWireframeCommand)));

    // Every mode must really change the view's chain, and must keep the other settings (the stats readout is the
    // view's; the command changes the chain's mode, not its switches).
    struct Case {
        const char8_t*            command;
        vn::graphics::ShadingMode mode;
        bool                      wireframe;
    };

    const Case cases[] = {
        { vn::app_shell::kShadingModeLitCommand,       vn::graphics::ShadingMode::Lit,       false },
        { vn::app_shell::kShadingModeFlatCommand,      vn::graphics::ShadingMode::Flat,      false },
        { vn::app_shell::kShadingModeUnlitCommand,     vn::graphics::ShadingMode::Unlit,     false },
        { vn::app_shell::kShadingModeNormalsCommand,   vn::graphics::ShadingMode::Normals,   false },
        { vn::app_shell::kShadingModeWireframeCommand, vn::graphics::ShadingMode::Wireframe, true  },
    };
    for (const Case& item : cases) {
        const auto result = commands.executeCommandAndWait(vn::String(item.command), vn::appfw::gui::resolveCommandTarget(&window));
        EXPECT_EQ(result.status(), vn::appfw::CommandStatus::Success) << "the command should succeed: " << result.message().as_std_str();
        EXPECT_EQ(scene_view->chain()->shadingMode(), item.mode);
        EXPECT_TRUE(vn::app_shell::isCurrentShadingMode(item.mode)) << "the button provider reads the same 3D area";
        EXPECT_TRUE(scene_view->chain()->isPassEnabled(vn::graphics::BuiltinPipeline::kStatsRole)) << "the command must not switch the stats readout off";
        // Wireframe is "program + rasterizer" overrides; the other modes must leave no rasterizer override behind.
        const auto polygon = scene_view->chain()->presentingPass() != nullptr ? scene_view->chain()->presentingPass()->polygonModeOverride()
                                                                              : std::optional<vn::graphics::PolygonMode>{};
        if (item.wireframe) {
            ASSERT_TRUE(polygon.has_value());
            EXPECT_EQ(*polygon, vn::graphics::PolygonMode::Line);
        }
        else {
            EXPECT_FALSE(polygon.has_value()) << "a non-wireframe mode must leave no rasterizer override";
        }
    }

    // The command changes the TARGET's view (one area, one picture): the target is resolved at dispatch (the current
    // document's view -> its control), and the command acts on that view - no focus, no concrete view class.
    EXPECT_EQ(scene_view, control->view()) << "the document's view is the control's view";

    // A chain the HOST built: the command only asks whether that chain can change its mode; it does not rebuild on the
    // host's behalf ("a chain someone else built is theirs to manage"). Swapping the control's view chain shows it.
    {
        vn::graphics::BuiltinPipelineDesc options;
        options.camera  = scene_view->camera();
        options.content = scene_view->scene();
        scene_view->setChain(vn::graphics::BuiltinPipeline::build(control->engine(), options));
    }
    ASSERT_NE(scene_view->chain(), nullptr);
    const auto host_chain_run =
        commands.executeCommandAndWait(vn::String(vn::app_shell::kShadingModeUnlitCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(host_chain_run.status(), vn::appfw::CommandStatus::Success);
    EXPECT_EQ(scene_view->chain()->shadingMode(), vn::graphics::ShadingMode::Unlit) << "a host-built chain changes mode too";

    // THE CHECKED STATE READS THAT CHAIN: `Unlit` is what the host's picture means now, so that button is checked (a
    // mode is a chain property and works through a chain the viewer did not build).
    EXPECT_TRUE(vn::app_shell::isCurrentShadingMode(vn::graphics::ShadingMode::Unlit));

    // A HOST FULL-SCREEN PICTURE STILL MEANS LIT: the checked state is the live chain's, not the request's stale path
    // (this viewer never built a picture, so its request still says Forward), and the deferred picture's mode is Lit.
    {
        vn::graphics::BuiltinPipelineDesc deferred_options;
        deferred_options.path    = vn::graphics::ShadingPath::Deferred;
        deferred_options.camera  = scene_view->camera();
        deferred_options.content = scene_view->scene();
        scene_view->setChain(vn::graphics::BuiltinPipeline::build(control->engine(), deferred_options));
    }
    EXPECT_TRUE(vn::app_shell::isCurrentShadingMode(vn::graphics::ShadingMode::Lit))
        << "a full-screen host picture means Lit, so its Lit button is checked";
    EXPECT_FALSE(vn::app_shell::isCurrentShadingMode(vn::graphics::ShadingMode::Flat))
        << "the same full-screen picture cannot express a non-Lit mode";

    const auto greyed_mode = commands.commandAvailability(
        vn::String(vn::app_shell::kShadingModeFlatCommand),
        vn::appfw::makeCommandAvailabilityContext(vn::appfw::Application::current(), vn::appfw::gui::resolveCommandTarget(&window)));
    EXPECT_FALSE(greyed_mode.isAvailable()) << "the same chain answer greys the mode button";

    // Presence: with no current document there is no shown view, so the dispatch resolves an empty target and the
    // framework refuses with NeedsView before the body runs.
    ASSERT_TRUE(documents.setCurrent(nullptr));
    const auto refused =
        commands.executeCommandAndWait(vn::String(vn::app_shell::kShadingModeWireframeCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(refused.status(), vn::appfw::CommandStatus::NotApplicable);
    EXPECT_FALSE(refused.message().empty()) << "the refusal says what is missing";
    EXPECT_TRUE(vn::appfw::gui::resolveCommandTarget(&window).isEmpty()) << "nothing is shown, so there is no target";
}

// 画面是宿主的（demo 的形状：视图自己建链、自己往上加自定义 pass）：shell 的"内置管线"这一族按钮必须全部置灰，
// 两条 path 一个都不勾 —— 请求里记着的 Forward 描述的是一幅没人画的画。
TEST(AppShellDisplayTest, ARecipeButtonIsGreyedWhileTheHostOwnsThePicture)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    ASSERT_NE(openModel(documents, u8"cube", meshstudio::makeBoxMesh()), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    auto*      control = view->renderControl();
    ASSERT_NE(control, nullptr);
    const auto scene_view = control->view();
    ASSERT_NE(scene_view, nullptr);
    ASSERT_NE(scene_view->chain(), nullptr) << "a shown view has its default chain";

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingLitCommand>(vn::String(vn::app_shell::kShadingModeLitCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetPipelineForwardCommand>(vn::String(vn::app_shell::kPipelineForwardCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetPipelineDeferredCommand>(vn::String(vn::app_shell::kPipelineDeferredCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::ToggleShadowsCommand>(vn::String(vn::app_shell::kShadowsCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::ToggleAntiAliasingCommand>(vn::String(vn::app_shell::kAntiAliasingCommand)));

    ASSERT_EQ(vn::appfw::gui::MainWindow::current(), &window);
    ASSERT_TRUE(control->viewer()->ownsPicture());

    // The host adopts its own chain on the view (the demo's shape, one step later): the viewer no longer owns the picture.
    {
        vn::graphics::BuiltinPipelineDesc options;
        options.camera  = scene_view->camera();
        options.content = scene_view->scene();
        scene_view->setChain(vn::graphics::BuiltinPipeline::build(control->engine(), options));
    }
    EXPECT_FALSE(control->viewer()->ownsPicture());

    // The stored request still says Forward, but nobody draws it: neither path button is checked.
    EXPECT_EQ(control->viewerOptions().recipe.path, vn::graphics::ShadingPath::Forward);
    EXPECT_FALSE(vn::app_shell::isCurrentRenderPath(vn::graphics::ShadingPath::Forward));
    EXPECT_FALSE(vn::app_shell::isCurrentRenderPath(vn::graphics::ShadingPath::Deferred));

    // Every recipe-family button is greyed before the click, with the host-picture sentence.
    const char8_t* const recipe_commands[] = { vn::app_shell::kPipelineForwardCommand, vn::app_shell::kPipelineDeferredCommand,
                                               vn::app_shell::kShadowsCommand, vn::app_shell::kAntiAliasingCommand };
    for (const char8_t* name : recipe_commands) {
        const vn::appfw::CommandAvailability answer = commands.commandAvailability(
            vn::String(name), vn::appfw::makeCommandAvailabilityContext(vn::appfw::Application::current(), vn::appfw::gui::resolveCommandTarget(&window)));
        const std::string label = vn::String(name).as_std_str();
        EXPECT_FALSE(answer.isAvailable()) << label;
        EXPECT_EQ(answer.reason, vn::appfw::CommandAvailabilityReason::NotApplicable) << label;
        EXPECT_FALSE(answer.detail.empty()) << label;
    }

    // A direct caller gets the greyed answer, not a failed rebuild, and the host's chain is untouched.
    const auto chain_before = scene_view->chain();
    const auto  forward =
        commands.executeCommandAndWait(vn::String(vn::app_shell::kPipelineForwardCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(forward.status(), vn::appfw::CommandStatus::NotApplicable);
    EXPECT_EQ(scene_view->chain(), chain_before);

    // A style button keeps working: a mode is a chain property, and the host's chain has one.
    const auto lit =
        commands.executeCommandAndWait(vn::String(vn::app_shell::kShadingModeLitCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(lit.status(), vn::appfw::CommandStatus::Success) << lit.message().as_std_str();
}

TEST(AppShellDisplayTest, AViewWithoutA3DAreaIsRefused)
{
    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingLitCommand>(vn::String(vn::app_shell::kShadingModeLitCommand)));

    // A target that HAS a presentation (`NeedsView` is satisfied) whose view derives no `gui::View3D`: the cast is the
    // ability answer, and the command refuses with a detail instead of dereferencing a null control.
    PlainDocument           document;
    PlainView               view(document);
    vn::appfw::CommandTarget target;
    target.document = &document;
    target.view     = &view;

    const auto result = commands.executeCommandAndWait(vn::String(vn::app_shell::kShadingModeLitCommand), target);
    EXPECT_EQ(result.status(), vn::appfw::CommandStatus::NotApplicable);
    EXPECT_FALSE(result.message().empty());
    EXPECT_NE(result.message().as_std_str().find("3D"), std::string::npos) << "the refusal names the missing 3D area";
}

TEST(AppShellDisplayTest, ThePipelineAndItsFeaturesAreSeparateSwitches)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    ASSERT_NE(openModel(documents, u8"cube", meshstudio::makeBoxMesh()), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    auto*      control = view->renderControl();
    ASSERT_NE(control, nullptr);
    const auto scene_view = control->view();
    ASSERT_NE(scene_view, nullptr);
    ASSERT_NE(scene_view->chain(), nullptr) << "a shown view has its default chain";

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingLitCommand>(vn::String(vn::app_shell::kShadingModeLitCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingFlatCommand>(vn::String(vn::app_shell::kShadingModeFlatCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingUnlitCommand>(vn::String(vn::app_shell::kShadingModeUnlitCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingNormalsCommand>(vn::String(vn::app_shell::kShadingModeNormalsCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetShadingWireframeCommand>(vn::String(vn::app_shell::kShadingModeWireframeCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetPipelineForwardCommand>(vn::String(vn::app_shell::kPipelineForwardCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::SetPipelineDeferredCommand>(vn::String(vn::app_shell::kPipelineDeferredCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::ToggleShadowsCommand>(vn::String(vn::app_shell::kShadowsCommand)));
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::ToggleAntiAliasingCommand>(vn::String(vn::app_shell::kAntiAliasingCommand)));

    // A SHADING MODE IS THE STYLE HALF: the recipe keeps the forward path, and the chain restates one pass.
    const auto to_flat = commands.executeCommandAndWait(vn::String(vn::app_shell::kShadingModeFlatCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(to_flat.status(), vn::appfw::CommandStatus::Success) << to_flat.message().as_std_str();
    EXPECT_EQ(control->viewerOptions().recipe.path, vn::graphics::ShadingPath::Forward);
    EXPECT_EQ(control->viewerOptions().style.mode, vn::graphics::ShadingMode::Flat);
    EXPECT_TRUE(vn::app_shell::isCurrentShadingMode(vn::graphics::ShadingMode::Flat));

    // A DEFERRED PICTURE CANNOT CARRY A NON-LIT MODE: the request is REFUSED (nothing changes), so the picture never
    // becomes a request that disagrees with what is drawn - the class the `effectivePath` repair used to hide.
    const auto chain_before     = scene_view->chain();
    const auto  refused_deferred = commands.executeCommandAndWait(vn::String(vn::app_shell::kPipelineDeferredCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(refused_deferred.status(), vn::appfw::CommandStatus::Failed) << "the pair is refused, not repaired";
    EXPECT_EQ(control->viewerOptions().recipe.path, vn::graphics::ShadingPath::Forward) << "nothing changed";
    EXPECT_EQ(control->viewerOptions().style.mode, vn::graphics::ShadingMode::Flat);
    EXPECT_EQ(scene_view->chain(), chain_before) << "and nothing was rebuilt";

    // THE ORDERED PATH A USER TAKES: back to Lit, then Deferred - one restatement, and the G-buffer is the evidence.
    const auto to_lit = commands.executeCommandAndWait(vn::String(vn::app_shell::kShadingModeLitCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(to_lit.status(), vn::appfw::CommandStatus::Success) << to_lit.message().as_std_str();
    EXPECT_TRUE(vn::app_shell::isCurrentShadingMode(vn::graphics::ShadingMode::Lit));
    const auto to_deferred = commands.executeCommandAndWait(vn::String(vn::app_shell::kPipelineDeferredCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(to_deferred.status(), vn::appfw::CommandStatus::Success) << to_deferred.message().as_std_str();
    EXPECT_EQ(control->viewerOptions().recipe.path, vn::graphics::ShadingPath::Deferred);
    EXPECT_EQ(control->viewerOptions().style.mode, vn::graphics::ShadingMode::Lit);
    EXPECT_NE(scene_view->chain()->target(vn::String(vn::graphics::BuiltinPipeline::kGBufferTarget)), nullptr);
    EXPECT_TRUE(vn::app_shell::isCurrentRenderPath(vn::graphics::ShadingPath::Deferred));
    EXPECT_TRUE(vn::app_shell::isCurrentShadingMode(vn::graphics::ShadingMode::Lit))
        << "the deferred picture means Lit, so the Lit button stays checked";
    EXPECT_FALSE(vn::app_shell::isCurrentShadingMode(vn::graphics::ShadingMode::Flat));

    // THE MODE BUTTONS ARE GREYED BECAUSE THE CHAIN SAYS SO (asked, not restated): a full-screen picture has no geometry
    // to shade, so a direct caller is refused with the same fact and nothing changes.
    const auto refused_flat = commands.executeCommandAndWait(vn::String(vn::app_shell::kShadingModeFlatCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(refused_flat.status(), vn::appfw::CommandStatus::NotApplicable);
    EXPECT_NE(refused_flat.message().as_std_str().find("Forward"), std::string::npos) << "the refusal names the path";
    EXPECT_EQ(control->viewerOptions().style.mode, vn::graphics::ShadingMode::Lit);

    const auto greyed_flat = commands.commandAvailability(
        vn::String(vn::app_shell::kShadingModeFlatCommand),
        vn::appfw::makeCommandAvailabilityContext(vn::appfw::Application::current(), vn::appfw::gui::resolveCommandTarget(&window)));
    EXPECT_FALSE(greyed_flat.isAvailable()) << "the button is greyed before the click";
    EXPECT_EQ(greyed_flat.reason, vn::appfw::CommandAvailabilityReason::NotApplicable);

    // ANTI-ALIASING IS A FORWARD FEATURE AND THE BUTTON SAYS SO (its field's own precondition, read by the command).
    const auto greyed_aa = commands.commandAvailability(
        vn::String(vn::app_shell::kAntiAliasingCommand),
        vn::appfw::makeCommandAvailabilityContext(vn::appfw::Application::current(), vn::appfw::gui::resolveCommandTarget(&window)));
    EXPECT_FALSE(greyed_aa.isAvailable()) << "a deferred picture cannot be multisampled";

    // Back to Forward: the style group becomes expressible again, and both feature buttons WORK.
    const auto to_forward = commands.executeCommandAndWait(vn::String(vn::app_shell::kPipelineForwardCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(to_forward.status(), vn::appfw::CommandStatus::Success) << to_forward.message().as_std_str();
    EXPECT_EQ(control->viewerOptions().recipe.path, vn::graphics::ShadingPath::Forward);
    EXPECT_TRUE(vn::app_shell::isCurrentRenderPath(vn::graphics::ShadingPath::Forward));

    const auto flat_again = commands.executeCommandAndWait(vn::String(vn::app_shell::kShadingModeFlatCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(flat_again.status(), vn::appfw::CommandStatus::Success) << flat_again.message().as_std_str();
    EXPECT_EQ(control->viewerOptions().style.mode, vn::graphics::ShadingMode::Flat);

    // S8: the shadows button is a RECIPE field - one restatement, and the request says what the picture now is.
    EXPECT_TRUE(vn::app_shell::isShadowsEnabled()) << "the construction recipe draws shadows";
    const auto shadows = commands.executeCommandAndWait(vn::String(vn::app_shell::kShadowsCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(shadows.status(), vn::appfw::CommandStatus::Success) << shadows.message().as_std_str();
    EXPECT_FALSE(control->viewerOptions().recipe.shadows);
    EXPECT_FALSE(vn::app_shell::isShadowsEnabled()) << "the checked state follows the request";

    // S9: and so is anti-aliasing - the picture target exists once the count is above 1.
    EXPECT_FALSE(vn::app_shell::isAntiAliasingEnabled()) << "one sample per pixel is the off state";
    const auto anti_aliasing = commands.executeCommandAndWait(vn::String(vn::app_shell::kAntiAliasingCommand), vn::appfw::gui::resolveCommandTarget(&window));
    EXPECT_EQ(anti_aliasing.status(), vn::appfw::CommandStatus::Success) << anti_aliasing.message().as_std_str();
    EXPECT_EQ(control->viewerOptions().recipe.samples, 4);
    EXPECT_TRUE(vn::app_shell::isAntiAliasingEnabled()) << "the checked state follows the request";
    EXPECT_NE(scene_view->chain()->target(vn::String(vn::graphics::BuiltinPipeline::kPictureTarget)), nullptr)
        << "the multisampled picture is a target the chain owns";
}

// 背面剔除是 STYLE 开关（ToggleBackfaceCullingCommand 是 StyleCommand）：一次声明差、不重建；勾选读的是活着的链。
TEST(AppShellDisplayTest, TheBackfaceCullingCommandTogglesTheStyleAndNeverRebuilds)
{
    vn::appfw::DocumentManager           documents;
    vn::appfw::gui::DocumentViewRegistry views;
    vn::appfw::gui::MainWindow           window;

    auto* docks = window.dockPanelManager();
    ASSERT_NE(docks, nullptr);
    vn::appfw::gui::CentralDocumentHost host(documents, views, *docks);

    ASSERT_TRUE(registerModelType(documents));
    ASSERT_TRUE(registerModelOpener(documents));
    ASSERT_TRUE(views.registerView(kMeshType, meshstudio::createRenderView));

    ASSERT_NE(openModel(documents, u8"cube", meshstudio::makeBoxMesh()), nullptr);
    auto* view = dynamic_cast<meshstudio::MeshRenderView*>(host.currentView());
    ASSERT_NE(view, nullptr);
    auto*      control = view->renderControl();
    ASSERT_NE(control, nullptr);
    const auto scene_view = control->view();
    ASSERT_NE(scene_view, nullptr);
    const auto chain = scene_view->chain();
    ASSERT_NE(chain, nullptr);
    ASSERT_NE(chain->picturePass(), nullptr);
    EXPECT_FALSE(vn::app_shell::isBackfaceCullingEnabled()) << "off by default: the content's cull state applies";

    vn::appfw::CommandManager commands(vn::appfw::Application::current());
    ASSERT_TRUE(commands.registerCommand<vn::app_shell::ToggleBackfaceCullingCommand>(vn::String(vn::app_shell::kBackfaceCullingCommand)));

    ASSERT_EQ(vn::appfw::gui::MainWindow::current(), &window);
    const auto target  = vn::appfw::gui::resolveCommandTarget(&window);
    const auto toggled = commands.executeCommandAndWait(vn::String(vn::app_shell::kBackfaceCullingCommand), target);
    EXPECT_EQ(toggled.status(), vn::appfw::CommandStatus::Success) << toggled.message().as_std_str();
    EXPECT_TRUE(control->viewerOptions().style.cull_backfaces);
    EXPECT_TRUE(chain->style().cull_backfaces);
    EXPECT_EQ(chain->picturePass()->declaration().state.cullMode, vn::graphics::CullMode::Back);
    EXPECT_EQ(scene_view->chain(), chain) << "a style switch never rebuilds";
    EXPECT_TRUE(vn::app_shell::isBackfaceCullingEnabled()) << "the checked provider reads the live chain";

    const auto off = commands.executeCommandAndWait(vn::String(vn::app_shell::kBackfaceCullingCommand), target);
    EXPECT_EQ(off.status(), vn::appfw::CommandStatus::Success) << off.message().as_std_str();
    EXPECT_FALSE(chain->style().cull_backfaces);
    EXPECT_FALSE(chain->picturePass()->declaration().state.cullMode.has_value())
        << "off resets the override; it is not CullMode::None";
    EXPECT_FALSE(vn::app_shell::isBackfaceCullingEnabled());
}
