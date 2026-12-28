#pragma once

#include <cstdint>

#include <vine/Colorf.hpp>
#include <vine/graphics/AttachmentPolicy.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/ShadingMode.hpp>
#include <vine/graphics/ShadingPath.hpp>

#include <vine/appfw/appfw_global.hpp>

namespace vn::graphics
{
class Scene;
}

VN_APPFWGUI_NS_BEGIN

/**
 * @brief WHAT THE CHAIN IS MADE OF: the passes and targets a viewer assembles. A change re-assembles the chain.
 *
 * @details
 * - A RECIPE FIELD IS ONE `PassDesc` CANNOT CARRY (`G14`): it decides which passes exist (`shadows`, `samples`, the
 *   overlays), which targets exist and what shape they are (the off-screen sizes), or a fact stated on EVERY row
 *   (`layer_mask`). So a change may allocate - a shadow map is a declared input of the pass that samples it, a sample
 *   count is the picture target's shape.
 * - IT NEVER LOOKS AT THE SHADING MODE. A mode is a style (`ViewStyle`), and the pass set no longer depends on it: a
 *   chain styled Unlit keeps the shadow pass its recipe declared. The old "a non-Lit mode on a Deferred request is
 *   built forward" repair is gone - the pair is refused instead (`setRecipe`).
 * - It is compared by value (`operator==`), so stating the same recipe again is nothing.
 */
struct VN_APPFW_API PipelineRecipe {
    /// How the opaque content is shaded - the structural choice (see ShadingPath).
    vn::graphics::ShadingPath path{ vn::graphics::ShadingPath::Forward };

    /// Whether the picture DRAWS the shadows its lights ask for (see BuiltinPipelineDesc::shadows).
    bool shadows{ true };

    /// Samples per pixel the picture is drawn with (1 = none; a Deferred path refuses more than 1).
    int samples{ 1 };

    /// Whether the area HAS an axis-gizmo overlay (whether it SHOWS is `ViewStyle::show_gizmo`).
    bool gizmo_overlay{ false };

    /// Whether the area HAS a frame-rate readout (whether it SHOWS is `ViewStyle::show_stats`).
    bool stats_overlay{ false };

    /// Whether the area HAS the interactive top-right ViewCube (whether it SHOWS is `ViewStyle::show_view_cube`).
    bool view_cube_overlay{ false };

    /// Deferred / multisampled picture size in pixels; 0 is the current surface size.
    int offscreen_width{ 0 };
    int offscreen_height{ 0 };

    /// Which layers of the content the area draws (see Node::setLayers / BuiltinPipelineDesc::layer_mask).
    std::uint32_t layer_mask{ vn::graphics::kAllLayers };

    /// Optional forward-only content scene drawn by the recipe's transparent pass (see BuiltinPipelineDesc::transparent).
    vn::sptr<vn::graphics::Scene> transparent;

    /**
     * @brief Answers whether the two recipes state the same chain.
     *
     * @param other Recipe to compare with.
     * @return true when every field is equal (the rebuild is then nothing at all).
     */
    bool operator==(const PipelineRecipe& other) const = default;
};

/**
 * @brief WHAT THE PICTURE MEANS AND WHICH DECLARED OVERLAYS SHOW: one pass' state. A change never allocates.
 *
 * @details
 * - THE PICTURE HALF IS `vn::graphics::PictureStyle` (`mode` + `cull_backfaces` + `background`): `mode` is `program` +
 *   `state.polygonMode` on the picture pass, `cull_backfaces` is `state.cullMode` on the picture's GEOMETRY passes
 *   (the picture pass for a forward picture, the G-buffer behind a full-screen picture), `background` is
 *   `attachments.color` on the picture pass' clear policy, and an overlay's visibility is that leaf pass' `enabled`.
 *   Each field is one `PassDesc` member (`G14`), so a change is one plan of the fields that differ and can never build
 *   or allocate - which is why a per-click choice is a style field and not a recipe one.
 * - IT MAY STILL BE REFUSED: the chain says whether it can express a mode (`PassChain::canExpress`), and a declaration
 *   diff landing inside a frame is refused like every other shape change. A refusal changes nothing.
 * - THE STYLE IS REMEMBERED EVEN WHEN THE OVERLAY IS ABSENT (`N12`): hiding the gizmo and then switching to a recipe
 *   without it must not lose the hide when the overlay comes back.
 */
struct VN_APPFW_API ViewStyle {
    /// What the picture MEANS (see ShadingMode). `Lit` is the absent override, so every chain can express it.
    vn::graphics::ShadingMode mode{ vn::graphics::ShadingMode::Lit };

    /// Whether a declared gizmo overlay is shown (meaningless while the recipe declares none).
    bool show_gizmo{ true };

    /// Whether a declared frame-rate readout is shown (meaningless while the recipe declares none).
    bool show_stats{ true };

    /// Whether a declared ViewCube is shown; hiding also withdraws its input control (meaningless while the recipe
    /// declares none).
    bool show_view_cube{ true };

    /// Whether the picture's geometry passes cull BACK faces - the viewport's backface-culling switch (ADR-2026-12-21):
    /// `true` maps their `state.cullMode` to `CullMode::Back`, `false` resets the override to the content's own word
    /// (`StateNode::setCullMode` / the material's `double_sided`). A viewing switch, so while set it beats
    /// content-authored culling; it never rebuilds (`C7`).
    bool cull_backfaces{ false };

    /// Colour the picture clears its empty pixels to, in linear light (see vn::graphics::AttachmentPolicy): the
    /// picture pass' attachment-0 clear. Defaults to the module's #333333 grey. `RenderControl` states it from the
    /// application palette's `QPalette::Window` colour and follows `GuiApplication::theme_changed`; a host may state
    /// its own through `setStyle`. A style field like the rest: one declaration diff, never a rebuild.
    vn::Colorf background{ vn::graphics::AttachmentPolicy::defaultClearColor() };

    /**
     * @brief Answers whether the two styles state the same picture.
     *
     * @param other Style to compare with.
     * @return true when every field is equal (the restate is then nothing at all).
     */
    bool operator==(const ViewStyle& other) const = default;
};

/**
 * @brief The pair, stated at CONSTRUCTION: there is no live setter (`setRecipe` / `setStyle` are the two verbs).
 *
 * @details
 * - ONE AGGREGATE, ONE JOB (`G8`): a place that has to state a whole configuration at once - a control's first
 *   attach, a preset - says both halves here. A live change goes through the verb that states ITS cost, and a setter
 *   over the pair would have to decide which half the caller changed, which is the rule `D13` rejects.
 *
 * @note The pair is coherent when it is ACCEPTED: `Viewer::setRecipe` refuses a recipe its current style cannot be
 *       expressed by, so `style.mode != Lit => recipe.path == Forward` holds of every pair a live viewer accepted. A
 *       pair handed at construction (or completed by `setStyle` before the first picture) is validated where it
 *       BECOMES a picture - the first build refuses an incoherent one with the viewer's own sentence, and the host
 *       states a coherent pair to draw.
 */
struct VN_APPFW_API ViewerOptions {
    PipelineRecipe recipe;
    ViewStyle      style;
};

VN_APPFWGUI_NS_END
