#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <optional>
#include <vector>

#include <vine/Ptr.hpp>

#include "AttachmentPolicy.hpp"
#include "Camera.hpp"
#include "DepthRange.hpp"
#include "DrawKind.hpp"
#include "ImageInput.hpp"
#include "Output.hpp"
#include "PassSelection.hpp"
#include "PassStage.hpp"
#include "RenderTarget.hpp"
#include "Scene.hpp"
#include "ShaderProgram.hpp"
#include "StateResolution.hpp"
#include "Target.hpp"
#include "Viewport.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief What a pass IS, as one value.
 *
 * @details
 * - What the engine does with it: `RenderEngine::applyPlan` turns the descriptor into the engine's ONE execution
 *   node (`RenderPass`, whose reading is selected by the descriptor's `kind`) and keeps that node as the single
 *   storage of the declaration - the node and the descriptor cannot drift apart, because the node IS a PassDesc
 *   (see RenderPass::declaration).
 * - `engine->applyPlan(Plan{ { desc } }, owner)` is the one way a declaration reaches the table (a pass that needs
 *   something the descriptor cannot state has no spelling: what is custom about a picture is data, not a subclass).
 * - What is NOT here: a descriptor cannot invent an execution (that is DrawKind), cannot be a subtree of
 *   content (Scene), and cannot decide how a backend draws (the program's own ABI). The state it states is
 *   the pass-scoped half of the ONE resolution table (see .ai/design/graphics-scene.md §4).
 *
 * @note
 * - Why a value and not a class: a pass used to be a configured `RenderPass` subclass, so adding a kind
 *   meant deriving a class and nothing could read the whole declaration at once (each setter had to
 *   announce it moved). A descriptor is the declaration read AS DATA - the engine can look at every pass
 *   of a frame together (which is what makes a COMPILED frame possible - RenderEngine::frameTable) and a
 *   caller writes a pass without adding a type.
 */
struct VN_GRAPHICS_API PassDesc {
    /// The pass' identity inside its plan and its contributor scope (see Plan): a plan diffs by this name, finds the
    /// pass back by it, and shows it in diagnostics / the frame table. It is not only a display label.
    String name;
    /// Where this pass belongs in the frame's order (see passStageOrder). Equal stages keep plan order.
    PassStage stage{ PassStage::Shading };
    /// An explicit order, overriding the stage's (the escape hatch a host-built pass may need).
    std::optional<int> order;
    /// How this pass executes (see DrawKind).
    DrawKind kind{ DrawKind::Scene };

    /// View the pass draws through (held; null issues NO DRAW - a Scene pass with content then announces its clear and
    /// nothing else, so it is a clear-only pass, not a pass that does nothing - see RenderPass::writesTarget).
    sptr<Camera> camera{ nullptr };
    /// Content a Scene pass draws (held). Null announces nothing at all, not even the target (see RenderPass::describe);
    /// an overlay pass may own its own scene.
    ///
    /// ONE FIELD, TWO READINGS - and the pass' KIND says which one applies: a Scene pass DRAWS this content, while a
    /// FULL-SCREEN pass draws one triangle and never walks it, so there the field states the content its picture SHOWS.
    /// That is not a decoration: `RenderEngine::frameResult()` answers `query.view` / `query.snapshot`
    /// (and `presentedCamera()` its camera half)
    /// from the pass a `RenderArea` presents with, so a baked picture whose window pass is a copy has to state what the
    /// copy shows or a query against "what the user sees" has nothing to aim with.
    sptr<Scene> content{ nullptr };

    /// WHERE this pass draws: the window, an explicit target, or a transient declared by identity (see Target).
    ///
    /// ONE FIELD: the kind says whether the window, @ref Target::target, or @ref Target::name / @ref Target::shape
    /// is meaningful, so "which of these wins" is not a question a reader has to answer.
    Target target{};

    /// WHAT this pass publishes for later passes (see Output).
    ///
    /// ONE FIELD: the name is the registry key, and @ref Output::kind says what the name covers.
    Output output{};

    /// The depth image this pass draws against when it is ANOTHER pass' (see DepthView).
    ///
    /// A deferred-lit composite that tests forward content against the G-buffer's depth is what this states.
    /// Unset means the target's own depth, which is the ordinary case. The PASS states the edge because the pass
    /// is what draws; the engine applies the declaration to the target when the pass is registered (the target's
    /// borrow is the mechanism a backend builds its framebuffer from). An ENGAGED INVALID view is the explicit
    /// statement "no borrowed depth" (it clears the mechanism the target had); the two are different statements.
    /// A declaration the engine refuses (a layered view, or one conflicting with the target's existing edge) is
    /// DROPPED from the adopted pass, not stored; restating it after the conflicting edge or pass is gone re-applies
    /// it (the refusal is per declaration, not a permanent ban).
    std::optional<DepthView> depth_view;

    /// What this pass READS, in declaration order: one entry per declaration, each naming one identity
    /// (see ImageInput::byImage / byTarget / byName / byTexture).
    ///
    /// ONE FIELD for the whole wiring: every reader of the pass - frame resolution, scheduling edges, the
    /// wiring checks, the frame table and `Plan::describe` - reads THIS list in THIS order, so a wire is
    /// resolved once and reported once. State the identity you HOLD: a target you own, the ImageRef a
    /// producer binds, a published name, or an imported texture (design `graphics-rendering.md` 2.13).
    /// The order is also what a FULL-SCREEN pass' imported textures bind in: they take the sampler bindings
    /// after the source's picture set, in this order (F14). A scene pass' material textures come from the
    /// draw's material, so there the list is the pass' wiring rather than a binding table.
    std::vector<ImageInput> inputs;

    /// What this pass does to its target's attachments, or unset for the KIND's own policy: a Scene pass clears both
    /// to the module's #333333 grey (see AttachmentPolicy::defaultClearColor), a full-screen pass clears neither
    /// because it composites over what is already there.
    ///
    /// ONE VALUE, because the questions are one: which attachments are reset, what a Clear writes, what each loads
    /// before the first draw, what each stores afterwards. A pass that keeps the picture and only resets depth states
    /// `AttachmentPolicy::depthOnly()`; a G-buffer states its other attachments' colours in `extra_colors`. A clear
    /// covers the WHOLE attachment (see AttachmentPolicy), not only this pass' viewport, so a pass that must reset
    /// depth inside its rectangle writes depth there instead of clearing.
    ///
    /// LINEAR colours, like every other authored colour in this module: a host holding an encoded one - a palette, a
    /// PNG, a `QColor` - states it with `Color(...).toLinear()`. Channels may exceed 1 for a floating-point target: an
    /// HDR clear is a value, not a clamped sample.
    std::optional<AttachmentPolicy> attachments;

    /// A sub-rectangle of the target to draw into (unset = the whole of it).
    std::optional<Viewport> viewport;

    /// The depth-buffer band this pass' draws are mapped into (unset = the whole buffer, i.e. no remapping).
    ///
    /// A pass carves a band out of the depth buffer so its content sits at a chosen depth regardless of where
    /// the geometry really is - the semantic-layer case (annotations over solids, an overlay over a scene)
    /// stated as one interval rather than as a second mechanism. The mapping is order-preserving, but a
    /// remapped depth is no longer a distance: a pass that states a band here is saying its target's depth is
    /// a LAYER value, so nothing else may read that depth back as geometry (see DepthRange).
    std::optional<DepthRange> depth_range;

    /// The program this pass draws through, or null for the default.
    ///
    /// ONE FIELD, TWO READINGS - and the pass' KIND says which one applies: a SCENE pass draws its
    /// content with this program OVERRIDE (every command's own program is replaced; null leaves each
    /// geometry's program - the ordinary case), while a FULL-SCREEN pass draws its one triangle through
    /// this program (null draws nothing, reported once). The frame-side split follows the execution: a
    /// Scene pass states it as the pass-wide override (`PassDraw::program_override_description`), a full-screen pass
    /// as its packet's program value (`DrawPacket::program_description`).
    sptr<ShaderProgram> program{ nullptr };

    /// What this pass says about the state of the content it draws - the PASS SIDE of the state priority table
    /// (see PassRenderState and resolveRenderState), or defaults for a pass that says nothing.
    ///
    /// ONE VALUE, and it is the same value the frame carries (`PassDraw::state`): a backend resolves a command's
    /// final state by folding this over what the content authored, so there is no second spelling of "the pass'
    /// depth policy / rasterisation override" and no function that rebuilds one from the other.
    /// - `depth` is a POLICY for content that authored none ("this slot tests and writes", "this slot is
    ///   translucent over what is already there", "this slot is an overlay"); content that authored a depth state
    ///   keeps it.
    /// - `polygonMode`, `pointSize` and `lineWidth` are OVERRIDES that beat every command the pass draws, because
    ///   they are viewing switches ("show me the edges", "show me this scene as points") that a content-authored
    ///   value must not be able to veto.
    /// - `topology` is the same kind of switch at the level of assembly: the DATA's topology (see Primitive) is
    ///   what the geometry is, and a pass that states one here reinterprets every command it draws. A Fullscreen
    ///   pass cannot state it - it draws one triangle, so the override would select nothing while still recompiling
    ///   its pipeline - and the plan refuses that declaration (`PlanProblemCode::FieldUnusedByKind`).
    ///
    /// The items a pass leaves unset are "this pass has no opinion", which is not the same as "set to the default":
    /// resolveRenderState fills those from the content, and only then from its defaults.
    PassRenderState state{};
    /// Which of the content's commands this pass records (see PassSelection), or `All` for everything its view
    /// collects.
    ///
    /// A DEPTH PASS STATES `Opaque`: what it writes is a map somebody else reads as occlusion, and a surface whose
    /// coverage is partial does not occlude anything (its depth would shadow what its blended colour only tints).
    /// The criterion is the sort's own (`DrawItem::isTransparent`), so a `Mask` material still casts - its cut-out
    /// reaches the map through the alpha threshold the colour pass applies, not through this selection
    /// (graphics-rendering.md §2.7, graphics-material.md §2.7).
    PassSelection selection{ PassSelection::All };
    /// Which layers of the CONTENT this pass draws (see Node::setLayers): a node whose layers do not
    /// intersect the mask is left out of the walk that fills this pass. kAllLayers (the default) draws
    /// everything - including content that declares no layers (kDefaultLayer) - so saying nothing is
    /// unchanged by layers existing. A mask instead of a layer or a list: one AND answers for a node, and
    /// "these two" is as cheap as "one". A mask of 0 selects nothing - legal, and reported once as a
    /// frame-plan problem, because a content pass that draws nothing is nearly always a mistake
    /// (see .ai/design/graphics-scene.md).
    std::uint32_t layer_mask{ kAllLayers };

    /// Whether this pass runs at all (a disabled pass keeps its declaration, costs nothing, and still counts
    /// as a declaration for the wiring checks).
    bool enabled{ true };
};

VN_GRAPHICS_NS_END
