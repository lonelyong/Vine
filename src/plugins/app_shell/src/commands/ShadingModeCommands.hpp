#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>
#include <vine/graphics/ShadingMode.hpp>

namespace vn::app_shell
{

/// Names of the five display-mode commands.
///
/// Constants, not scattered literals: the ribbon installs buttons for the same five names (see
/// AppShellUi.cpp), so a rename happens here once.
inline constexpr const char8_t* kShadingModeLitCommand       = u8"set_shading_lit";
inline constexpr const char8_t* kShadingModeFlatCommand      = u8"set_shading_flat";
inline constexpr const char8_t* kShadingModeUnlitCommand     = u8"set_shading_unlit";
inline constexpr const char8_t* kShadingModeNormalsCommand   = u8"set_shading_normals";
inline constexpr const char8_t* kShadingModeWireframeCommand = u8"set_shading_wireframe";

/**
 * @brief Answers whether the current command target's 3D area draws in this shading mode.
 *
 * @details
 * - This is the toggle a ribbon button reports (RibbonButton::setCheckedProvider): "is this one of the five modes
 *   the picture is in right now". It reads the same target a command dispatch would resolve, so the highlight and the
 *   command always talk about the same view.
 * - It reads the mode the target's VIEWER was asked to show (RenderControl::viewerOptions().mode), not the chain that
 *   happens to be built: the request survives a surface that has not attached yet, and a rejected request leaves it
 *   unchanged.
 * - false when there is no target (no document/window) or when the target view has no 3D area - in both cases no mode
 *   is "on".
 * - The five buttons are views of one state, not five independent flags: exactly one of them is checked at a time.
 *
 * @param mode Mode to test.
 * @return true when the target area's request is @p mode.
 */
bool isCurrentShadingMode(vn::graphics::ShadingMode mode);

/**
 * @brief Common part of the "display mode" commands: set the shading mode of the CURRENT view.
 *
 * One command per mode (not one "cycle" command): every entry has a name the user can read, and nobody has to click
 * twice to learn where a cycle currently is. The mode itself is `vn::graphics::ShadingMode` (graphics owns the five
 * values); these commands only answer "which view to change" and hand the mode to that view's chain
 * (`PassChain::setShadingMode()` - see "which chain" below).
 *
 * **Why the shell owns them**: a shading mode is a base capability of a presentation with a 3D area, not a feature of
 * one document type. The commands live in the shared `app_shell` plugin so every product gets them, and they declare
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
 * **Which chain**: the view's recipe (which chain, whether it has a gizmo or a stats readout) belongs to `PassChain`;
 * the mode is the one item a built chain can still change. `RenderControl::setShadingMode()` gets it: the control
 * knows whether it built that chain and can change it in place (no rebuild) or rebuilds once with the new mode (a
 * deferred chain has no geometric pass to change; the rebuild follows the solid path's precondition chain, see
 * `PassChain::effectivePath()`). "How to rebuild" belongs to the area's owner; the command does not decide it.
 *
 * After a successful change the command requests one frame (`RenderControl::requestFrame()`): the control draws on
 * demand, so a mode change only edits the chain's state and produces no frame by itself. A request, not an immediate
 * draw: the frame lands on the next display-sync beat and several requests in one beat merge, so the command does not
 * block on frame time (the same division of labour as `ModelRenderView::selectAt()`).
 *
 * **The mode belongs to the view, not the document**: every document carries its own view, so switching documents
 * shows the default (Lit) again. Letting it follow the document would store it in the document - an editor-level
 * concern (a document carries data only, see `ModelDocument`).
 */
class ShadingModeCommand : public vn::appfw::Command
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
     * @brief Runs the change: sets the target view's chain to the mode (see the class note for the guards and the chain).
     */
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;

  protected:
    /**
     * @brief The mode this command sets.
     */
    virtual vn::graphics::ShadingMode mode() const = 0;
};

/**
 * @brief Solid: full lighting (the default).
 */
class SetShadingLitCommand : public ShadingModeCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingLitCommand, kShadingModeLitCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Lit: ambient + key + fill light (default)");
    }

  protected:
    vn::graphics::ShadingMode mode() const override
    {
        return vn::graphics::ShadingMode::Lit;
    }
};

/**
 * @brief Flat: the same lighting, with per-face normals (a shape is visible even without vertex normals).
 */
class SetShadingFlatCommand : public ShadingModeCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingFlatCommand, kShadingModeFlatCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Flat: per-face normals (every pixel of a triangle shares one direction)");
    }

  protected:
    vn::graphics::ShadingMode mode() const override
    {
        return vn::graphics::ShadingMode::Flat;
    }
};

/**
 * @brief Unlit: only the surface colour (material / texture / vertex colour), no lighting term.
 */
class SetShadingUnlitCommand : public ShadingModeCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingUnlitCommand, kShadingModeUnlitCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Unlit: surface colour only - tells a wrong shape apart from wrong lighting");
    }

  protected:
    vn::graphics::ShadingMode mode() const override
    {
        return vn::graphics::ShadingMode::Unlit;
    }
};

/**
 * @brief Normals: view-space normals as colour (blue faces the camera).
 */
class SetShadingNormalsCommand : public ShadingModeCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingNormalsCommand, kShadingModeNormalsCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Normals: view-space normals as colour (shows orientation, missing or flipped normals)");
    }

  protected:
    vn::graphics::ShadingMode mode() const override
    {
        return vn::graphics::ShadingMode::Normals;
    }
};

/**
 * @brief Wireframe: only the triangle edges, in the unlit surface colour.
 */
class SetShadingWireframeCommand : public ShadingModeCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingWireframeCommand, kShadingModeWireframeCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Wireframe: only the triangle edges (shows how the mesh is connected)");
    }

  protected:
    vn::graphics::ShadingMode mode() const override
    {
        return vn::graphics::ShadingMode::Wireframe;
    }
};

} // namespace vn::app_shell
