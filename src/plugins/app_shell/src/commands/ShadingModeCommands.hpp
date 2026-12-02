#pragma once

#include <cstdint>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>
#include <vine/graphics/ShadingMode.hpp>
#include <vine/graphics/ShadingPath.hpp>

namespace vn::app_shell
{

/// Names of the display commands the Render tab binds.
///
/// Constants, not scattered literals: the ribbon installs buttons for the same names (see AppShellUi.cpp), so a
/// rename happens here once. Two dimensions: the pipeline commands switch the structural path, the shading commands
/// switch a feature of the FORWARD pipeline, and the two planned-feature commands are UI placeholders that refuse
/// until the viewer's request carries their field (see .ai/backlog/graphics.md).
inline constexpr const char8_t* kShadingModeLitCommand       = u8"set_shading_lit";
inline constexpr const char8_t* kShadingModeFlatCommand      = u8"set_shading_flat";
inline constexpr const char8_t* kShadingModeUnlitCommand     = u8"set_shading_unlit";
inline constexpr const char8_t* kShadingModeNormalsCommand   = u8"set_shading_normals";
inline constexpr const char8_t* kShadingModeWireframeCommand = u8"set_shading_wireframe";
inline constexpr const char8_t* kPipelineForwardCommand      = u8"set_pipeline_forward";
inline constexpr const char8_t* kPipelineDeferredCommand     = u8"set_pipeline_deferred";
inline constexpr const char8_t* kShadowsCommand              = u8"toggle_shadows";
inline constexpr const char8_t* kAntiAliasingCommand         = u8"toggle_anti_aliasing";

/**
 * @brief Answers whether the current command target's 3D area draws in this shading mode on the FORWARD path.
 *
 * @details
 * - This is the toggle a ribbon button reports (RibbonButton::setCheckedProvider): "is this one of the five forward
 *   modes the picture is in right now". It reads the same target a command dispatch would resolve, so the highlight
 *   and the command always talk about the same view.
 * - It reads the state the target's VIEWER was asked to show (RenderControl::viewerOptions()), not the chain that
 *   happens to be built: the request survives a surface that has not attached yet, and a rejected request leaves it
 *   unchanged. The request is a PAIR, so this is false while the requested path is Deferred even when the mode is Lit.
 * - false when there is no target (no document/window) or when the target view has no 3D area - in both cases no
 *   choice is "on".
 * - Together with isCurrentRenderPath() the buttons are views of TWO dimensions, not independent flags: the current
 *   path always has exactly one checked button, and on the forward path the current mode has one too (on Deferred no
 *   mode button is checked - that path shades only Lit).
 *
 * @param mode Mode to test.
 * @return true when the target area's request is the forward path with @p mode.
 */
bool isCurrentShadingMode(vn::graphics::ShadingMode mode);

/**
 * @brief Answers whether the current command target's 3D area was asked to draw on this shading path.
 *
 * @details
 * - The deferred button's checked state. The request is a pair (path, mode), and the deferred command selects
 *   Deferred + Lit, so an area asked for Deferred reports true here and false for every shading mode.
 * - Reads the REQUEST (RenderControl::viewerOptions().path), like isCurrentShadingMode: it survives a surface that has
 *   not attached yet.
 * - false when there is no target or the target view has no 3D area.
 *
 * @param path Path to test (the ribbon asks for Deferred today).
 * @return true when the target area's request is @p path.
 */
bool isCurrentRenderPath(vn::graphics::ShadingPath path);

/**
 * @brief Common part of the "display" commands: one dimension of how the CURRENT view is drawn.
 *
 * @details
 * - TWO DIMENSIONS, each owned by its own command family: a PIPELINE command switches the structural path
 *   (Forward / Deferred), and a SHADING command switches a viewing mode. The mode is a feature of the FORWARD
 *   pipeline - a deferred picture has no geometry pass to shade (`BuiltinPipeline::effectivePath`) - so a shading command
 *   is available only while the requested path is Forward (see availability()) and never switches the path itself.
 *   Switching to Deferred clamps the requested mode to Lit; switching back leaves Lit for the user to change.
 * - One command per choice (not one "cycle" command): every entry has a name the user can read, and nobody has to
 *   click twice to learn where a cycle currently is. The values themselves are graphics vocabulary
 *   (`vn::graphics::ShadingPath` / `ShadingMode`); these commands only answer "which view to change".
 *
 * **Why the shell owns them**: how a 3D area is drawn is a base capability of any presentation, not a feature of one
 * document type. The commands live in the shared `app_shell` plugin so every product gets them, and they declare
 * `CommandFlags::NeedsView` only - "the dispatch resolved a presentation target" - because the document type has no
 * say (a demo view with a 3D area is as valid a target as a model view).
 *
 * **Registration**: `VN_DECLARE_COMMAND`, like the shell's other commands: the plugin manager flushes the module's
 * queue when the plugin is registered, so the commands are listed and refused by the same rules in every host,
 * whether or not a window exists.
 *
 * **Which view**: the target the dispatch resolved (`CommandExecutionContext::target()`) - the target is the view, and
 * the view has a 3D area only when it implements `gui::View3D` (the command casts the interface; a failed cast IS
 * "no area", see `View3D.hpp`). The command therefore knows no concrete view class and does not ask "which window is
 * current": the target travels with the execution, so two windows answer separately. Presence is the framework's
 * declaration (`NeedsView`); the ability is the command's own cast, which refuses with `NotApplicable` and a detail.
 *
 * **Which change**: a shading command is the ONE item a built forward chain can still change, so it stays free
 * (`RenderControl::setShadingMode`, one declaration diff). A pipeline command changes the chain's structure and is one
 * pipeline build (`RenderControl::setViewerOptions`, see `BuiltinPipeline::effectivePath`). The area owner decides how to
 * rebuild; the command only names the wanted state.
 *
 * After a successful change the command requests one frame (`RenderControl::requestFrame()`): the control draws on
 * demand, so a mode change only edits the chain's state and produces no frame by itself. A request, not an immediate
 * draw: the frame lands on the next display-sync beat and several requests in one beat merge, so the command does not
 * block on frame time (the same division of labour as `ModelRenderView::selectAt()`).
 *
 * **The state belongs to the view, not the document**: every document carries its own view, so switching documents
 * shows the default (Forward + Lit) again. Letting it follow the document would store it in the document - an
 * editor-level concern (a document carries data only, see `ModelDocument`).
 */
class RenderPipelineCommand : public vn::appfw::Command
{
  public:
    /// Which dimension of the display request a command owns.
    enum class Dimension : std::uint8_t
    {
        Pipeline, // set_pipeline_*: the structural path (Forward / Deferred).
        Shading,  // set_shading_*: a viewing mode of the FORWARD pipeline.
    };

  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Display");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::NeedsView;
    }

    /**
     * @brief Adds the dynamic half: the target must have a 3D area, and a shading mode needs the forward pipeline.
     */
    vn::appfw::CommandAvailability availability(const vn::appfw::CommandContext& context) const override;

    /**
     * @brief Runs the change: writes this command's dimension into the target view's request.
     */
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;

  protected:
    /**
     * @brief The dimension this command owns (a Pipeline command reads path(), a Shading command reads mode()).
     */
    virtual Dimension dimension() const = 0;

    /**
     * @brief The path a Pipeline command selects (ignored by a Shading command, whose pipeline must already be Forward).
     */
    virtual vn::graphics::ShadingPath path() const
    {
        return vn::graphics::ShadingPath::Forward;
    }

    /**
     * @brief The mode a Shading command selects (ignored by a Pipeline command).
     */
    virtual vn::graphics::ShadingMode mode() const
    {
        return vn::graphics::ShadingMode::Lit;
    }
};

/**
 * @brief Solid: full lighting (the default).
 */
class SetShadingLitCommand : public RenderPipelineCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingLitCommand, kShadingModeLitCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Lit: ambient + key + fill light (default)");
    }

  protected:
    Dimension dimension() const override
    {
        return Dimension::Shading;
    }

    vn::graphics::ShadingMode mode() const override
    {
        return vn::graphics::ShadingMode::Lit;
    }
};

/**
 * @brief Flat: the same lighting, with per-face normals (a shape is visible even without vertex normals).
 */
class SetShadingFlatCommand : public RenderPipelineCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingFlatCommand, kShadingModeFlatCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Flat: per-face normals (every pixel of a triangle shares one direction)");
    }

  protected:
    Dimension dimension() const override
    {
        return Dimension::Shading;
    }

    vn::graphics::ShadingMode mode() const override
    {
        return vn::graphics::ShadingMode::Flat;
    }
};

/**
 * @brief Unlit: only the surface colour (material / texture / vertex colour), no lighting term.
 */
class SetShadingUnlitCommand : public RenderPipelineCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingUnlitCommand, kShadingModeUnlitCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Unlit: surface colour only - tells a wrong shape apart from wrong lighting");
    }

  protected:
    Dimension dimension() const override
    {
        return Dimension::Shading;
    }

    vn::graphics::ShadingMode mode() const override
    {
        return vn::graphics::ShadingMode::Unlit;
    }
};

/**
 * @brief Normals: view-space normals as colour (blue faces the camera).
 */
class SetShadingNormalsCommand : public RenderPipelineCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingNormalsCommand, kShadingModeNormalsCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Normals: view-space normals as colour (shows orientation, missing or flipped normals)");
    }

  protected:
    Dimension dimension() const override
    {
        return Dimension::Shading;
    }

    vn::graphics::ShadingMode mode() const override
    {
        return vn::graphics::ShadingMode::Normals;
    }
};

/**
 * @brief Wireframe: only the triangle edges, in the unlit surface colour.
 */
class SetShadingWireframeCommand : public RenderPipelineCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingWireframeCommand, kShadingModeWireframeCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Wireframe: only the triangle edges (shows how the mesh is connected)");
    }

  protected:
    Dimension dimension() const override
    {
        return Dimension::Shading;
    }

    vn::graphics::ShadingMode mode() const override
    {
        return vn::graphics::ShadingMode::Wireframe;
    }
};

/**
 * @brief Forward: draw the opaque content straight into the lit image (the default pipeline).
 */
class SetPipelineForwardCommand : public RenderPipelineCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetPipelineForwardCommand, kPipelineForwardCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Forward: draw the content straight into the lit image (default)");
    }

  protected:
    Dimension dimension() const override
    {
        return Dimension::Pipeline;
    }
};

/**
 * @brief Deferred: a G-buffer pass plus one fullscreen lighting pass (Lit only - a deferred picture has no geometry
 *        pass to shade, so the mode is clamped to Lit and every shading mode stays a forward feature).
 */
class SetPipelineDeferredCommand : public RenderPipelineCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetPipelineDeferredCommand, kPipelineDeferredCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Deferred: G-buffer + one fullscreen lighting pass (Lit only)");
    }

  protected:
    Dimension dimension() const override
    {
        return Dimension::Pipeline;
    }

    vn::graphics::ShadingPath path() const override
    {
        return vn::graphics::ShadingPath::Deferred;
    }
};

/**
 * @brief Common part of the PLANNED-feature commands: the button exists, the operation does not.
 *
 * @details
 * - Both graphics SEAMS exist (2026-12-02) and neither is a live switch: a shadow map is a declared input of the pass
 *   that samples it (`BuiltinPipelineDesc::shadows`, and the light asks for it), and multisampling changes the picture's
 *   own target shape (`BuiltinPipelineDesc::samples`) - so switching either REBUILDS the view's chain. That rebuild is
 *   what is missing here: the request a viewer carries (`ViewerOptions`) has no field for either yet (backlog `S8` /
 *   `S9`). The two buttons make the planned place visible; they refuse from availability() AND from the body, with the
 *   reason in the tooltip, so nothing pretends to work.
 * - When those fields land, the commands become real ones; the names and the buttons stay.
 */
class PlannedFeatureCommand : public vn::appfw::Command
{
  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Display");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::NeedsView;
    }

    /**
     * @brief Always refuses with the planned-feature reason (the button is greyed with it in the tooltip).
     */
    vn::appfw::CommandAvailability availability(const vn::appfw::CommandContext& context) const override;

    /**
     * @brief Always refuses with the planned-feature reason (the guard for a direct caller).
     */
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;

  protected:
    /**
     * @brief The sentence naming what is planned and missing.
     */
    virtual String featureDetail() const = 0;
};

/**
 * @brief Shadows: a planned feature (on/off), not implemented yet.
 */
class ToggleShadowsCommand final : public PlannedFeatureCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ToggleShadowsCommand, kShadowsCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Shadows: on/off (planned; not implemented yet)");
    }

  protected:
    String featureDetail() const override
    {
        return vn::appfw::translate("app_shell", "Not implemented yet: shadows are a planned feature (see the backlog)");
    }
};

/**
 * @brief Anti-aliasing: a planned feature, not implemented yet.
 */
class ToggleAntiAliasingCommand final : public PlannedFeatureCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ToggleAntiAliasingCommand, kAntiAliasingCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Anti-aliasing: on/off (planned; not implemented yet)");
    }

  protected:
    String featureDetail() const override
    {
        return vn::appfw::translate("app_shell", "Not implemented yet: anti-aliasing is a planned feature (see the backlog)");
    }
};

} // namespace vn::app_shell
