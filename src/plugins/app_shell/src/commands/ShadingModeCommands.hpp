#pragma once

#include <cstdint>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/command_export.hpp>
#include <vine/appfw/gui/ViewerOptions.hpp>
#include <vine/graphics/ShadingMode.hpp>
#include <vine/graphics/ShadingPath.hpp>

namespace vn::appfw::gui
{

class Viewer;

} // namespace vn::appfw::gui

namespace vn::app_shell
{

/// Names of the display commands the shell's Render tab binds.
///
/// Constants, not scattered literals: the ribbon installs buttons for the same names (see AppShellUi.cpp), so a
/// rename happens here once. TWO FAMILIES, one per half of the display request: a style command states what the
/// picture MEANS (one declaration diff, no build), a recipe command states what the chain is MADE OF (one
/// restatement). A button therefore states its cost by which family it belongs to, and no rule about the picture
/// lives in this plugin.
inline constexpr const char8_t* kShadingModeLitCommand       = u8"set_shading_lit";
inline constexpr const char8_t* kShadingModeFlatCommand      = u8"set_shading_flat";
inline constexpr const char8_t* kShadingModeUnlitCommand     = u8"set_shading_unlit";
inline constexpr const char8_t* kShadingModeNormalsCommand   = u8"set_shading_normals";
inline constexpr const char8_t* kShadingModeWireframeCommand = u8"set_shading_wireframe";
inline constexpr const char8_t* kBackfaceCullingCommand      = u8"toggle_backface_culling";
inline constexpr const char8_t* kPipelineForwardCommand      = u8"set_pipeline_forward";
inline constexpr const char8_t* kPipelineDeferredCommand     = u8"set_pipeline_deferred";
inline constexpr const char8_t* kShadowsCommand              = u8"toggle_shadows";
inline constexpr const char8_t* kAntiAliasingCommand         = u8"toggle_anti_aliasing";

/**
 * @brief Answers whether the current command target's 3D area draws in this shading mode on a picture that can carry one.
 *
 * @details
 * - TWO FACTS, ONE OWNER: the live CHAIN answers both what the picture means and whether it can express @p mode (so a
 *   host's own chain reads correctly). A full-screen picture (the deferred one, or a host chain built the same way)
 *   means Lit and can express Lit, so the Lit button stays checked while the non-Lit modes stay unchecked and greyed;
 *   a chain with no picture pass checks none.
 * - Before the first build there is no chain, and the request stands in: the builder's description-side ask decides
 *   whether the picture can express the mode, the stored style which mode it means.
 *
 * @param mode Mode to test.
 * @return true when the target area's live picture is in @p mode and can carry one.
 */
bool isCurrentShadingMode(vn::graphics::ShadingMode mode);

/**
 * @brief Answers whether the current command target's 3D area shows the built-in picture for this path.
 *
 * @details
 * - Only the viewer's own picture has a path: while a host holds the picture (`Viewer::ownsPicture()` is false) neither
 *   path is checked, even though the stored request still names one.
 *
 * @param path Path to test (the ribbon asks for Deferred today).
 * @return true when the target area's picture is @p path.
 */
bool isCurrentRenderPath(vn::graphics::ShadingPath path);

/**
 * @brief Answers whether the current command target's own picture DRAWS the shadows its lights ask for.
 *
 * @details
 * - It is a REQUEST fact (`PipelineRecipe::shadows`), so it answers only while the request is the picture: a host's
 *   own pass or chain is not the viewer's to rebuild, and its shadow state is the host's question.
 * - Shadows are on by default: the construction recipe declares `shadows = true`, so a viewer that owns its picture
 *   reports true until the button states otherwise.
 *
 * @return true when the target's own picture is declared to draw shadows.
 */
bool isShadowsEnabled();

/**
 * @brief Answers whether the current command target's own picture is multisampled (more than one sample per pixel).
 *
 * @details
 * - It is the same kind of REQUEST fact as `isShadowsEnabled()` (`PipelineRecipe::samples`), answered under the same
 *   ownership rule: a host's picture names its own sample count, not this viewer's request.
 * - `samples > 1` is the switch, because any count above one is the feature the button toggles on and off.
 *
 * @return true when the target's own picture is declared with more than one sample.
 */
bool isAntiAliasingEnabled();

/**
 * @brief Answers whether the current command target's 3D area culls back faces in its picture's geometry passes.
 *
 * @details
 * - THE LIVE CHAIN'S ANSWER (`PassChain::style()`): it reads the declared cull override of the picture's geometry
 *   passes, so a host chain's picture reads correctly - a style works through a chain the viewer did not build,
 *   unlike a recipe fact. Before the first build there is no chain, and the stored style is the request.
 * - The switch beats content-authored culling (`StateNode::setCullMode`, a material's `double_sided`) while on, and
 *   resets the override while off, so the button reports the view's switch, not any material's word.
 *
 * @return true when the target area's picture geometry passes cull back faces (or the stored style asks for it
 *         before a build).
 */
bool isBackfaceCullingEnabled();

/**
 * @brief Common part of every Render-tab item: what the button asks, and the ONE verb that states it.
 *
 * @details
 * - AVAILABILITY IS ASKED, NOT RESTATED: `availableOn` puts the question to the object that knows (the live chain's
 *   own rule), so the ribbon's greying follows the library instead of a table copied into this plugin (`D12`).
 * - A REFUSAL IS CARRIED: the verb can answer no (a mode the picture cannot express, a declaration diff landing inside
 *   a frame), and the command reports it as a failure with the graphics layer's own sentence rather than claiming
 *   success.
 * - After a successful change the command requests one frame (`View3D::requestFrame()`): the area draws on demand, so
 *   a change only edits the chain's state and produces no frame by itself.
 */
class DisplayCommand : public vn::appfw::Command
{
  public:
    String group() const override
    {
        return vn::appfw::translate("app_shell", "Display");
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements declared;
        declared.needs_view = true;
        return declared;
    }

    vn::appfw::CommandAvailability availability(const vn::appfw::CommandAvailabilityContext& context) const override;
    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;

  protected:
    /**
     * @brief Whether this command states a RECIPE field, which re-assembles the chain.
     *
     * @details
     * - A recipe command needs a picture the viewer owns (`Viewer::ownsPicture()`): a host-declared pass or a chain the
     *   host adopted is not the viewer's to rebuild, so the button is greyed (NotApplicable) instead of failing on the
     *   click. This is the family's own precondition: a field's `availableOn()` does not repeat it.
     * - A style command never asks: a mode is a chain property and restates the live chain whoever built it.
     *
     * @return true for every recipe command.
     */
    virtual bool changesRecipe() const
    {
        return false;
    }

    /**
     * @brief Answers whether @p viewer can honour this choice right now.
     *
     * @param viewer The target's picture request.
     * @return true when the verb this command uses would be accepted.
     */
    virtual bool availableOn(const vn::appfw::gui::Viewer& viewer) const = 0;

    /**
     * @brief The sentence a greyed button carries (what the missing thing needs).
     *
     * @return The tooltip text.
     */
    virtual vn::String unavailableDetail() const = 0;

    /**
     * @brief States this choice on @p viewer.
     *
     * @param viewer The target's picture request.
     * @return false when the graphics layer refused it (nothing changed).
     */
    virtual bool apply(vn::appfw::gui::Viewer& viewer) const = 0;
};

/// A choice of what the picture MEANS: one declaration diff on the live chain, never a build.
class StyleCommand : public DisplayCommand
{
  protected:
    bool apply(vn::appfw::gui::Viewer& viewer) const final;

    /**
     * @brief Writes this command's field(s) into @p style.
     *
     * @param style The style the target area currently states.
     */
    virtual void choose(vn::appfw::gui::ViewStyle& style) const = 0;
};

/// A choice of what the chain is MADE OF: one restatement of the view's scope.
class RecipeCommand : public DisplayCommand
{
  protected:
    /**
     * @brief A recipe choice rebuilds the chain, so it needs a picture the viewer owns.
     *
     * @return true, always.
     */
    bool changesRecipe() const final
    {
        return true;
    }

    bool apply(vn::appfw::gui::Viewer& viewer) const final;

    /**
     * @brief Writes this command's field(s) into @p recipe.
     *
     * @param recipe The recipe the target area currently states.
     */
    virtual void choose(vn::appfw::gui::PipelineRecipe& recipe) const = 0;
};

/// Solid: full lighting (the default).
class SetShadingLitCommand : public StyleCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingLitCommand, kShadingModeLitCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Lit: ambient + key + fill light (default)");
    }

  protected:
    bool availableOn(const vn::appfw::gui::Viewer& viewer) const override;
    vn::String unavailableDetail() const override;
    void choose(vn::appfw::gui::ViewStyle& style) const override
    {
        style.mode = vn::graphics::ShadingMode::Lit;
    }
};

/// Flat: the same lighting, with per-face normals (a shape is visible even without vertex normals).
class SetShadingFlatCommand : public StyleCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingFlatCommand, kShadingModeFlatCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Flat: per-face normals (every pixel of a triangle shares one direction)");
    }

  protected:
    bool availableOn(const vn::appfw::gui::Viewer& viewer) const override;
    vn::String unavailableDetail() const override;
    void choose(vn::appfw::gui::ViewStyle& style) const override
    {
        style.mode = vn::graphics::ShadingMode::Flat;
    }
};

/// Unlit: only the surface colour (material / texture / vertex colour), no lighting term.
class SetShadingUnlitCommand : public StyleCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingUnlitCommand, kShadingModeUnlitCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Unlit: surface colour only - tells a wrong shape apart from wrong lighting");
    }

  protected:
    bool availableOn(const vn::appfw::gui::Viewer& viewer) const override;
    vn::String unavailableDetail() const override;
    void choose(vn::appfw::gui::ViewStyle& style) const override
    {
        style.mode = vn::graphics::ShadingMode::Unlit;
    }
};

/// Normals: view-space normals as colour (blue faces the camera).
class SetShadingNormalsCommand : public StyleCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingNormalsCommand, kShadingModeNormalsCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Normals: view-space normals as colour (shows orientation, missing or flipped normals)");
    }

  protected:
    bool availableOn(const vn::appfw::gui::Viewer& viewer) const override;
    vn::String unavailableDetail() const override;
    void choose(vn::appfw::gui::ViewStyle& style) const override
    {
        style.mode = vn::graphics::ShadingMode::Normals;
    }
};

/// Wireframe: only the triangle edges, in the unlit surface colour.
class SetShadingWireframeCommand : public StyleCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetShadingWireframeCommand, kShadingModeWireframeCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Wireframe: only the triangle edges (shows how the mesh is connected)");
    }

  protected:
    bool availableOn(const vn::appfw::gui::Viewer& viewer) const override;
    vn::String unavailableDetail() const override;
    void choose(vn::appfw::gui::ViewStyle& style) const override
    {
        style.mode = vn::graphics::ShadingMode::Wireframe;
    }
};

/// Backface culling: the picture's geometry passes drop back faces (a viewing switch - a STYLE command: one
/// declaration diff, never a build).
class ToggleBackfaceCullingCommand final : public StyleCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ToggleBackfaceCullingCommand, kBackfaceCullingCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Backface culling: drop the back faces of the viewed content (a viewing switch, no rebuild)");
    }

  protected:
    bool availableOn(const vn::appfw::gui::Viewer& viewer) const override;
    vn::String unavailableDetail() const override;
    void choose(vn::appfw::gui::ViewStyle& style) const override
    {
        style.cull_backfaces = !style.cull_backfaces;
    }
};

/// Forward: draw the opaque content straight into the lit image (the default pipeline).
class SetPipelineForwardCommand : public RecipeCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetPipelineForwardCommand, kPipelineForwardCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Forward: draw the content straight into the lit image (default)");
    }

  protected:
    bool availableOn(const vn::appfw::gui::Viewer& viewer) const override;
    vn::String unavailableDetail() const override;
    void choose(vn::appfw::gui::PipelineRecipe& recipe) const override
    {
        recipe.path = vn::graphics::ShadingPath::Forward;
    }
};

/// Deferred: a G-buffer pass plus one fullscreen lighting pass (Lit only - a Deferred picture has no geometry pass).
class SetPipelineDeferredCommand : public RecipeCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(SetPipelineDeferredCommand, kPipelineDeferredCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Deferred: G-buffer + one fullscreen lighting pass (Lit only)");
    }

  protected:
    bool availableOn(const vn::appfw::gui::Viewer& viewer) const override;
    vn::String unavailableDetail() const override;
    void choose(vn::appfw::gui::PipelineRecipe& recipe) const override
    {
        recipe.path = vn::graphics::ShadingPath::Deferred;
    }
};

/// Shadows: whether the picture draws the shadows its lights ask for (one recipe field, one restatement).
class ToggleShadowsCommand final : public RecipeCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ToggleShadowsCommand, kShadowsCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Shadows: on/off (a shadow map is a declared input, so the picture is rebuilt)");
    }

  protected:
    bool availableOn(const vn::appfw::gui::Viewer& viewer) const override;
    vn::String unavailableDetail() const override;
    void choose(vn::appfw::gui::PipelineRecipe& recipe) const override
    {
        recipe.shadows = !recipe.shadows;
    }
};

/// Anti-aliasing: 4x multisampling on the forward picture (a recipe field: the picture target's shape).
class ToggleAntiAliasingCommand final : public RecipeCommand
{
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(ToggleAntiAliasingCommand, kAntiAliasingCommand)

  public:
    String description() const override
    {
        return vn::appfw::translate("app_shell", "Anti-aliasing: 4x multisampling of the forward picture (rebuilds)");
    }

  protected:
    bool availableOn(const vn::appfw::gui::Viewer& viewer) const override;
    vn::String unavailableDetail() const override;
    void choose(vn::appfw::gui::PipelineRecipe& recipe) const override
    {
        recipe.samples = recipe.samples > 1 ? 1 : 4;
    }
};

} // namespace vn::app_shell
