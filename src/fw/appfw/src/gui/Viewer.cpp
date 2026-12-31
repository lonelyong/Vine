#include <vine/appfw/gui/Viewer.hpp>

#include <utility>
#include <vector>

#include <vine/graphics/BuiltinPipeline.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderArea.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/graphics/ViewCube.hpp>

VN_APPFWGUI_NS_BEGIN

struct Viewer::Impl {
    /// The engine the chain is built on and registered with.
    sptr<vn::graphics::RenderEngine> engine;
    /// The area this viewer draws.
    sptr<vn::graphics::RenderArea> surface;
    /// The view that draws the area.
    sptr<vn::graphics::SceneView> view;
    /// What the chain is made of, and what its picture means (two owners; see ViewerOptions).
    PipelineRecipe recipe{};
    ViewStyle      style{};
    /// THE CHAIN THIS VIEWER BUILT. Holding it is what answers "is the picture still mine" - a host chain adopted on
    /// the same view is a different object, so the recipe verbs refuse (2.7 / `N11`).
    sptr<vn::graphics::PassChain> chain;
    /// The per-view interactive cube, created lazily when a recipe first declares it and kept across chain rebuilds;
    /// its overlay and control are registered only while this viewer owns a picture that declares and shows it.
    sptr<vn::graphics::ViewCube> view_cube;

    mutable bool foreign_view_reported  = false;
    mutable bool not_mine_reported      = false;
    mutable bool incoherent_reported    = false;

    /**
     * @brief Reports, once per viewer, a view that does not draw through this viewer's engine.
     */
    void reportForeignView() const
    {
        if (foreign_view_reported || engine == nullptr) {
            return;
        }
        foreign_view_reported = true;
        report(u8"appfw.viewer.foreign_view",
               u8"Viewer: a view bound to another engine cannot draw this area (its passes are registered on that "
               u8"engine's frame), so it was refused");
    }

    /**
     * @brief Reports, once, that a recipe verb was refused because the picture belongs to a host.
     */
    void reportNotMine() const
    {
        if (not_mine_reported) {
            return;
        }
        not_mine_reported = true;
        report(u8"appfw.viewer.picture_not_mine",
               u8"Viewer: this area's picture is a host's (a pass declared on the area, or a chain adopted on the "
               u8"view), so the recipe was refused; release() or the host's own verbs own it now");
    }

    /**
     * @brief Reports, once, that a recipe was refused because the style cannot be expressed by it.
     */
    void reportIncoherent(const vn::graphics::ShadingPath path) const
    {
        if (incoherent_reported) {
            return;
        }
        incoherent_reported = true;
        report(u8"appfw.viewer.incoherent_request",
               path == vn::graphics::ShadingPath::Deferred
                   ? u8"Viewer: a Deferred picture has no geometry pass to shade, so the requested shading mode "
                     u8"cannot be expressed; state Forward first (nothing was changed)"
                   : u8"Viewer: the requested picture cannot express the current shading mode; nothing was changed");
    }

    /**
     * @brief Reports one host finding (the viewer is the layer above the engine, so the origin says so).
     */
    void report(const char8_t* code, const char8_t* message) const
    {
        if (engine == nullptr) {
            return;
        }
        vn::graphics::RenderDiagnostic diagnostic;
        diagnostic.origin   = vn::graphics::DiagnosticOrigin::Host;
        diagnostic.severity = vn::graphics::DiagnosticSeverity::Warning;
        diagnostic.category = vn::graphics::DiagnosticCategory::UnsupportedRequest;
        diagnostic.code     = code;
        diagnostic.message  = message;
        engine->reportDiagnostic(diagnostic);
    }

    /**
     * @brief Whether this viewer may build, adopt and rebuild: the picture is not yet a host's.
     *
     * "Nothing is presented yet, or the area presents this view AND the view's chain is the one this viewer built."
     * A host's main pass on the area, or the host's own chain on this view, ends it (2.7).
     */
    bool ownsPicture() const
    {
        if (view == nullptr) {
            return false;
        }
        // THE VIEW'S CHAIN IS THE QUESTION, not only the one this viewer remembers: a host that adopted its chain
        // before the viewer's first build leaves `chain` null here, and reading that as "nothing taken over" is how a
        // recipe verb replaced the host's picture (the demo's order: passes and pipeline first, then the attach).
        if (view->chain() != nullptr && view->chain() != chain.get()) {
            return false; // a chain this viewer did not build
        }
        if (surface != nullptr && surface->hasPresentation() && surface->presentedView() != view.get()) {
            return false; // the host declared its own pass on this area
        }
        return true;
    }

    /**
     * @brief The recipe as far as the builder's STRUCTURE goes (the contextual fields are filled in where it is built).
     */
    static vn::graphics::BuiltinPipelineDesc descOf(const PipelineRecipe& recipe)
    {
        vn::graphics::BuiltinPipelineDesc desc;
        desc.path             = recipe.path;
        desc.shadows          = recipe.shadows;
        desc.samples          = recipe.samples;
        desc.offscreen_width  = recipe.offscreen_width;
        desc.offscreen_height = recipe.offscreen_height;
        desc.layer_mask       = recipe.layer_mask;
        desc.transparent      = recipe.transparent;
        return desc;
    }

    /**
     * @brief States @p wanted on @p chain_to_style: the fields that DIFFER, as one plan, and never a build.
     *
     * @details
     * - WHAT ALREADY IS WHAT THE STYLE SAYS IS NOT RESTATED: a host may call setStyle on every refresh (a model
     *   change, a widget repaint), and a rebuild replays a style the fresh chain may already mean - so the statement
     *   is the diff, and an equal style commits nothing at all.
     * - THE DIFF IS ONE PLAN (`G4` / `G10`): the picture's style (`PictureStyle`: the mode, the backface-culling
     *   switch and the background colour) and each declared overlay's enabled flag are stated together (see
     *   PassChain::restyle), so a refusal leaves the picture as it was instead of half styled.
     *
     * @param chain_to_style The live chain (or the freshly built one, before it is adopted).
     * @param wanted   The style to state.
     * @param remember Whether this viewer's stored style follows (only for a chain it built).
     * @return true when the chain now states @p wanted.
     */
    bool styleChain(vn::graphics::PassChain& chain_to_style, const ViewStyle& wanted, const bool remember)
    {
        vn::graphics::PictureStyle wanted_picture;
        wanted_picture.mode           = wanted.mode;
        wanted_picture.cull_backfaces = wanted.cull_backfaces;
        wanted_picture.background     = wanted.background;
        const bool picture_changes    = chain_to_style.style() != wanted_picture;

        std::vector<vn::graphics::PassDesc> rows;
        const auto overlay_row = [&chain_to_style, &rows](const char8_t* role_name, const bool show) {
            // An overlay's visibility is its LEAF pass' enabled flag, and a style fact for an overlay this recipe does
            // not declare is remembered rather than reported: it applies again when the overlay comes back (`N12`).
            const vn::sptr<vn::graphics::RenderPass> pass = chain_to_style.passByRole(String(role_name));
            if (pass == nullptr || pass->isEnabled() == show) {
                return; // not declared by this recipe, or already what the style says
            }
            vn::graphics::PassDesc desc = pass->declaration();
            desc.enabled                = show;
            rows.push_back(std::move(desc));
        };
        overlay_row(vn::graphics::BuiltinPipeline::kGizmoRole, wanted.show_gizmo);
        overlay_row(vn::graphics::BuiltinPipeline::kStatsRole, wanted.show_stats);
        overlay_row(vn::graphics::BuiltinPipeline::kViewCubeRole, wanted.show_view_cube);

        if (!picture_changes && rows.empty()) {
            if (remember) {
                style = wanted;
            }
            return true;
        }
        // THE PICTURE'S STYLE IS ONE STATEMENT: when its mode OR its cull switch moved, the ONE restyle call states
        // the whole PictureStyle and the chain maps it; a pure row change (an overlay) keeps the picture as it is.
        const vn::graphics::ChainOutcome outcome = picture_changes ? chain_to_style.restyle(wanted_picture, rows) : chain_to_style.restate(rows);
        const bool                       stated  = outcome.applied();
        if (stated && remember) {
            style = wanted;
        }
        return stated;
    }

    /**
     * @brief Re-assembles the chain from the recipe, adopts it, and replays the style on it.
     *
     * @return true when the view now draws the recipe (the caller keeps or restores the request on false).
     */
    bool rebuild()
    {
        if (engine == nullptr || view == nullptr) {
            return false;
        }

        // The request is the host-facing half; the CONTEXTUAL fields are filled in HERE, because this is the party
        // that knows them: the gizmo mirrors the view's camera, and the overlays are laid out in device pixels.
        const double ratio = surface != nullptr && surface->pixelRatio() > 0.0 ? surface->pixelRatio() : 1.0;

        vn::graphics::BuiltinPipelineDesc desc = descOf(recipe);
        desc.gizmo.source_camera               = recipe.gizmo_overlay ? view->camera() : nullptr;
        desc.gizmo.pixel_ratio                 = ratio;
        desc.fps.enabled                       = recipe.stats_overlay;
        desc.fps.pixel_ratio                   = ratio;
        if (recipe.view_cube_overlay) {
            if (view_cube == nullptr) {
                view_cube = vn::make_shared<vn::graphics::ViewCube>();
            }
            view_cube->setSourceCamera(view->camera());
            desc.view_cube.cube = view_cube;
        }
        desc.camera                            = view->camera();
        desc.content                           = view->scene();

        // THE PAIR IS CHECKED BEFORE ANYTHING IS REPLACED: a picture whose pass set leaves no geometry to shade cannot
        // carry the current mode, and a build followed by that refusal would already have restated the VIEW's rows
        // (the rebuild's scope). So the BUILDER answers for the shape it is about to assemble - the description side
        // of the rule `PassChain::canExpress` answers for a live chain (`D9`: one rule, not one per layer).
        if (!vn::graphics::BuiltinPipeline::canExpress(desc.path, style.mode)) {
            reportIncoherent(recipe.path);
            return false;
        }

        // THE VIEW IS THE SCOPE (`T94` / `T95`): a rebuild states the view's rows again, so the ones that survive are
        // updated in place (node and backend state kept) and the ones the new recipe dropped are removed.
        vn::sptr<vn::graphics::PassChain> built = vn::graphics::BuiltinPipeline::build(engine, desc, view->passScope());
        if (built == nullptr) {
            return false; // the build reports what it refused
        }
        if (!styleChain(*built, style, /*remember*/ false)) {
            return false;
        }
        chain = std::move(built);
        // Adopting the chain is what gives the area its picture: the surface size behind it and the layout steps are
        // applied by the view itself, and the area keeps resolving the view's pass from the new chain.
        view->setChain(chain);
        syncViewCubeChrome();
        return true;
    }

    /** @brief Withdraws this viewer's cube from the view when it is the attached navigation chrome. */
    void withdrawViewCubeChrome()
    {
        if (view != nullptr && view_cube != nullptr && view->navigationChrome() == view_cube.get()) {
            view->setNavigationChrome(nullptr);
        }
    }

    /**
     * @brief Keeps the ViewCube navigation chrome attached exactly while this viewer's picture declares and shows its overlay.
     *
     * @details
     * - The navigation chrome belongs to the cube this viewer owns and is attached through `SceneView`: it exists only
     *   while this viewer owns the picture, the recipe declares the overlay, and the LIVE chain's leaf pass is enabled.
     *   A refused style change, a rebuilt chain without the cube, or a host takeover therefore cannot leave invisible
     *   chrome intercepting input.
     */
    void syncViewCubeChrome()
    {
        if (view == nullptr) {
            return;
        }
        const bool active = view_cube != nullptr && recipe.view_cube_overlay && ownsPicture() && chain != nullptr &&
                            view->chain() == chain.get() &&
                            chain->isPassEnabled(String(vn::graphics::BuiltinPipeline::kViewCubeRole));
        if (!active) {
            withdrawViewCubeChrome();
            return;
        }
        if (view->navigationChrome() != view_cube.get()) {
            view->setNavigationChrome(view_cube.get());
        }
    }
};

Viewer::Viewer(const sptr<vn::graphics::RenderEngine>& engine,
               const sptr<vn::graphics::RenderArea>&   surface,
               sptr<vn::graphics::SceneView>           view,
               const ViewerOptions&                    initial)
  : d(new Impl())
{
    d->engine = engine;
    d->surface = surface;
    d->recipe  = initial.recipe;
    d->style   = initial.style;
    if (view != nullptr) {
        // The area's view: registered from the start, but with no chain and no declaration - the first attach is
        // where the request becomes a picture (see takeArea), so a host that never touches the viewer pays no build
        // until there is an area to draw into.
        d->view = std::move(view);
    }
}

Viewer::~Viewer()
{
    // A destructor never leaves a borrowed navigation chrome behind: withdraw ours while both the view and the cube are
    // still whole (the callback-lifetime rule).
    d->withdrawViewCubeChrome();
    delete d;
}

ViewerOptions Viewer::viewerOptions() const
{
    return ViewerOptions{ d->recipe, d->style };
}

bool Viewer::setRecipe(const PipelineRecipe& recipe)
{
    if (d->engine == nullptr || d->view == nullptr) {
        return false;
    }
    if (d->view->engine() != d->engine) {
        d->reportForeignView();
        return false;
    }
    if (!d->ownsPicture()) {
        d->reportNotMine();
        return false;
    }
    if (recipe == d->recipe && d->chain != nullptr && d->view->chain() == d->chain.get()) {
        return true; // the realized picture is this recipe: nothing to state
    }

    const PipelineRecipe previous = d->recipe;
    d->recipe                     = recipe;
    if (!d->rebuild()) {
        // The builder (or the pair's coherence) refused the request: the previous chain stays in place, so the previous
        // recipe does too - the two describe the same picture.
        d->recipe = previous;
        return false;
    }

    // The picture is declared on the area unless the host brought one of its own (a pass a host declared is not
    // overruled, and the area reports a second presentation by itself - see RenderArea::present).
    if (d->surface != nullptr && d->surface->presentedView() != d->view.get()) {
        (void)d->surface->present(*d->view);
    }
    return true;
}

bool Viewer::setStyle(const ViewStyle& style)
{
    if (d->view == nullptr) {
        return false;
    }
    const sptr<vn::graphics::PassChain> live = d->view->chain();
    if (live == nullptr) {
        // Nothing draws yet: the style is what the first build will state.
        d->style = style;
        return true;
    }
    // THE STORED VALUE FOLLOWS ONLY A CHAIN THIS VIEWER BUILT: a host's picture is the host's, and the request keeps
    // describing the picture this viewer owns (`G1`).
    const bool remember = live == d->chain;
    const bool styled   = d->styleChain(*live, style, remember);
    if (styled) {
        d->syncViewCubeChrome();
    }
    return styled;
}

bool Viewer::setShadingMode(vn::graphics::ShadingMode mode)
{
    ViewStyle style = d->style;
    style.mode      = mode;
    return setStyle(style);
}

bool Viewer::release(const sptr<vn::graphics::SceneView>& view)
{
    if (view == nullptr || d->view == nullptr || d->view != view) {
        return false;
    }
    if (d->surface != nullptr) {
        // Withdrawing the declaration is what takes the picture out of the area; the chain stays adopted on the view,
        // which is the host's again (see the declaration).
        (void)d->surface->dismiss(d->view);
    }
    d->withdrawViewCubeChrome();
    d->chain = nullptr;
    d->view  = nullptr;
    return true;
}

sptr<vn::graphics::SceneView> Viewer::view() const
{
    return d->view;
}

bool Viewer::isActive() const
{
    if (d->surface == nullptr || d->view == nullptr) {
        return false;
    }
    // The area's answer, not a remembered one: a host-declared pass IS the picture there, and a declaration
    // dismissed elsewhere is gone from here too.
    return d->surface->presentedView() == d->view.get();
}

bool Viewer::ownsPicture() const
{
    return d->ownsPicture();
}

void Viewer::takeArea()
{
    if (d->surface == nullptr || d->view == nullptr) {
        return;
    }
    // A pass a host declared means the host took the area over - build nothing and declare nothing, which is what
    // keeps a default chain from being drawn beside it.
    if (d->surface->hasPresentation() && d->surface->presentedView() == nullptr) {
        return;
    }
    if (d->view->chain() == nullptr && d->ownsPicture()) {
        // The recipe the host stated (the defaults, when it never did) becomes its chain here, where an area exists.
        // A picture the host already owns is not built beside: the same question the recipe verbs ask (see
        // ownsPicture) - an area presenting another view, or a chain of the host's on this view, ends it.
        (void)d->rebuild();
    }
    if (d->view->chain() != nullptr) {
        (void)d->surface->present(*d->view);
    }
}

VN_APPFWGUI_NS_END
