#pragma once
#include <vine/appfw/appfw_global.hpp>

#include <vine/Ptr.hpp>

#include <vine/appfw/gui/ViewerOptions.hpp>
#include <vine/graphics/ShadingMode.hpp>

namespace vn::graphics
{

class PassChain;
class RenderEngine;
class RenderArea;
class SceneView;

} // namespace vn::graphics

VN_APPFWGUI_NS_BEGIN

/**
 * @brief The REQUEST half of one render area: the picture it draws is built from a recipe and styled by a style.
 *
 * One render area draws one picture (see RenderArea), and this is the object that turns "how the host wants it
 * drawn" into the chain that draws it. The request is TWO VALUES with two owners (`G14`): a `PipelineRecipe` decides
 * what the chain is made of (a change re-assembles it), a `ViewStyle` decides what its picture means (a change states
 * the fields that differ, as one plan, and never allocates). The aggregate `ViewerOptions` states both at construction and has no live
 * setter (`D13`) - `setRecipe` and `setStyle` are the two verbs, each stating its own cost.
 *
 * WHAT IT IS NOT. It is not an owner of the area's presentation: isActive() READS it (a pass a host declared there, a
 * view released elsewhere), so this class never holds a second answer; view() is the view it draws with. It is not a
 * layout engine (no split, no weight: one area draws one view), not a base class for "kinds of viewers" (the
 * difference between viewers is the VALUE of their requests), and not a second configuration surface beside the
 * recipe and the style.
 *
 * WHAT IT BORROWS. The engine (chains are built on it), the area (its presentation is declared into, its ratio fills
 * the overlays' context) and the view (the picture's camera and content). All three must outlive this object, which
 * is why a Viewer is owned by whoever owns the area (RenderControl hands one out through viewer()).
 *
 * THE TAKEOVER. An area is presented by this viewer's view unless a host declared a main pass of its OWN on the area
 * (RenderArea::present(RenderPass)), which is what keeps the default chain from being built beside it. A host that
 * adopts its own chain on the SAME view is not an area takeover but it is not this viewer's picture either: the
 * recipe verbs then refuse, while the style verbs keep answering through whatever chain is live. `release(view)`
 * gives the view back.
 */
class VN_APPFW_API Viewer {
  public:
    /**
     * @brief Creates a viewer for one render area, drawing the area with @p view.
     *
     * The view is registered here with @p initial and neither a chain nor a declaration: the first attach builds its
     * chain and declares it (takeArea), while a host that configures it before the attach builds it through
     * setRecipe. Nothing is built until there is an area to draw into.
     *
     * @param engine  Engine the chain is built on and registered with.
     * @param surface The area whose picture this viewer builds.
     * @param view    The view that draws the area; null leaves the viewer with no view.
     * @param initial The request stated at construction (the defaults when omitted).
     */
    Viewer(const sptr<vn::graphics::RenderEngine>& engine,
           const sptr<vn::graphics::RenderArea>&   surface,
           sptr<vn::graphics::SceneView>           view,
           const ViewerOptions&                    initial = ViewerOptions{});

    /**
     * @brief Destroys the viewer.
     *
     * The chain stays adopted on its view and the area keeps whatever was declared: a viewer owns a request, not a
     * declaration.
     */
    ~Viewer();

  public:
    /**
     * @brief Gets the request this viewer holds: the recipe its chain was last built from and the style it states.
     *
     * @return The pair (the construction value until one was stated).
     */
    ViewerOptions viewerOptions() const;

    /**
     * @brief Re-assembles the chain for @p recipe: the one allocating verb.
     *
     * @details
     * - IT IS A RESTATEMENT OF THE VIEW'S SCOPE (`T94`): the rows are updated in place and the ones the new recipe no
     *   longer names are removed (`T95`), so a row that survives keeps its node and everything the backend keyed by it.
     * - THE PAIR IS VALIDATED FIRST: when the current style's mode cannot be expressed by the picture @p recipe
     *   describes (`style.mode != Lit => recipe.path == Forward`), the call is refused BEFORE anything is replaced.
     *   The ask is the BUILDER's (`BuiltinPipeline::canExpress`), not the chain's: asking the chain would mean building
     *   it, and the build already restates this view's rows. A refused call changes nothing - recipe, chain and style
     *   stay as they were.
     * - THE CURRENT STYLE IS REPLAYED on the new chain, so a rebuild never resets the picture the user set up.
     * - STATING THE SAME RECIPE IS NOTHING (`operator==`), including before the first attach.
     *
     * @param recipe What the chain is to be made of.
     * @return true when the chain now is @p recipe (built, or already); false when it was refused (nothing changed).
     */
    bool setRecipe(const PipelineRecipe& recipe);

    /**
     * @brief States @p style on the live chain: the one non-allocating verb.
     *
     * @details
     * - ONLY THE FIELDS THAT DIFFER, AS ONE PLAN: the picture pass' program override and polygon mode, its
     *   background colour, its geometry passes' cull override, and one leaf pass' enabled flag per declared overlay
     *   (see PassChain::restyle). It never builds, registers a pass or allocates.
     * - IT CAN BE REFUSED: the chain refuses a mode its picture pass cannot express (a full-screen picture has no
     *   geometry to shade), and a shape change landing inside a frame is refused like every other. A refusal changes
     *   nothing - not even the fields stated beside the refused one.
     * - THROUGH A CHAIN THIS VIEWER DID NOT BUILD the change still lands - a mode is a chain property - but it is NOT
     *   remembered in this viewer's style: the host's picture is the host's, and the stored value keeps describing the
     *   picture this viewer built (`G1`; the defect the old `d->options.mode` write was).
     * - WITH NO CHAIN YET (nothing draws) the style is stored for the first build and the call answers true.
     *
     * @param style What the picture is to mean (including its background colour) and which declared overlays show.
     * @return true when the live chain now states @p style (or it was stored for the first build); false when refused.
     */
    bool setStyle(const ViewStyle& style);

    /**
     * @brief Switches the shading mode: `setStyle` with one field replaced.
     *
     * @param mode The viewing mode to switch to.
     * @return true when the area now shades in @p mode (see setStyle for the refusals).
     */
    bool setShadingMode(vn::graphics::ShadingMode mode);

    /**
     * @brief Gives the view back to the host: the area's picture leaves this viewer.
     *
     * The declaration this viewer made is withdrawn (RenderArea::dismiss), the view and the chain are forgotten
     * (the chain stays ADOPTED on the view, so a host that takes the picture over replaces it rather than starting from
     * nothing), and the reference this viewer held is dropped - the view is the host's again.
     *
     * @param view View to give back (the one this viewer draws with).
     * @return true when @p view was this viewer's view.
     */
    bool release(const sptr<vn::graphics::SceneView>& view);

    /**
     * @brief Gets the view that draws this area, or null when the viewer has none.
     *
     * @return The view this viewer builds for and declares (shared with this viewer), or an empty handle when it has
     *         none.
     */
    [[nodiscard]] sptr<vn::graphics::SceneView> view() const;

    /**
     * @brief Whether this viewer is the area's presenter: the area shows its view and no pass a host declared.
     *
     * @return true when this viewer's view presents the area and no host-declared pass does.
     */
    bool isActive() const;

    /**
     * @brief Whether this viewer's recipe verbs can act: the area shows this view and the view draws this viewer's chain.
     *
     * @details
     * - true while nobody has taken the picture over: no pass a host declared presents the area, and the view's chain
     *   is either absent or the one this viewer built.
     * - false is a real answer, not a failure: a host that declared its own pass or adopted its own chain owns the
     *   picture - including a chain adopted BEFORE this viewer's first build (the demo's order: passes and pipeline
     *   first, then the session), which is why the question reads the view and not only the chain this viewer remembers.
     *   `setRecipe()` refuses in that state; the style verbs still answer through the live chain.
     *
     * @return true when the recipe verbs may change the picture.
     */
    bool ownsPicture() const;

    /**
     * @brief Claims the area for this viewer's view, if no pass a host declared presents it.
     *
     * A view with no chain gets one built from the recipe (the defaults, when the host never configured it) and is
     * then declared on the area. A pass a host declared means the host took the area over - nothing is built and
     * nothing is declared. A picture this viewer does not own is not built beside either (the recipe verbs' own
     * question, see the class note): an area that already presents ANOTHER view keeps its picture, while a chain the
     * HOST adopted on this view is still declared, which is how a host's picture reaches the area through the view.
     * Idempotent: declaring the same view twice is one presentation.
     */
    void takeArea();

  private:
    struct Impl;
    Impl* const d;
};

VN_APPFWGUI_NS_END
