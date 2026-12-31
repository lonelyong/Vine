#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <memory>
#include <optional>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/Ptr.hpp>

#include "ContentId.hpp"
#include "ViewPlacement.hpp"

VN_GRAPHICS_NS_BEGIN

using vn::geom::spatial::Aabbd;
using vn::math::Mat4d;

class Group;

namespace detail
{
class NodeChangeObserver;
class NodeSubscription;
class ScenePublisher;
} // namespace detail

/// Every layer: the default on the pass side (a mask that states nothing draws every layer), so a scene whose
/// nodes say nothing about layers is drawn exactly as it was before layers existed.
inline constexpr std::uint32_t kAllLayers = 0xFFFFFFFFu;

/// The layer a node is in when it declares none (see Node::layers): the ordinary picture.
///
/// A DEFAULT BIT rather than "every layer", which is the choice three.js / Unity / Qt3D made and the one this
/// SDK needs: a selective mask exists to LEAVE CONTENT OUT (the shadow pass drawing only casters), and with
/// "undeclared = every layer" every non-caster would have to be declared before it could be excluded. Here,
/// declaring the few items that ARE in a named layer is enough.
inline constexpr std::uint32_t kDefaultLayer = 1u << 0;

/**
 * @brief What a node's caches had to recompute since construction (see Node::cacheStats).
 *
 * @details
 * - OBSERVABILITY, NOT STATE: nothing in the engine reads these values and no decision depends on
 *   them, so a copy answers a question about the node as well as the node itself would.
 * - One counter per cache: the subtree box (subtreeBounds, keyed by the node's own bounds stamp) and
 *   the subtree layer union (subtreeLayerUnion, keyed by the process-wide layer epoch).
 * - A steady walk adds nothing to either - a moving camera included, because a subtree box lives in the
 *   node's own frame. A count that keeps rising while nothing announced a change means a key is too
 *   eager, which is the whole reason these exist.
 * - 32 bits is deliberate: a counter that wraps after four billion rebuilds has already answered the
 *   question, and keeping it small keeps it out of the node's layout argument.
 */
struct NodeCacheStats
{
    std::uint32_t bounds_recomputes{ 0 };      ///< How many times the subtree box was rebuilt from the children.
    std::uint32_t layer_union_recomputes{ 0 }; ///< How many times the subtree layer union was rebuilt.
};

/**
 * @brief Base class of every scene-graph node.
 *
 * @details
 * - The conventional base of the scene hierarchy: Group aggregates children, MatrixTransform (matrix),
 *   PositionAttitudeTransform (position / attitude / scale) and AutoTransform (billboard) place a subtree,
 *   StateNode applies render state, Geometry carries vertex data. Node itself provides only the shared
 *   identity - name, subtree visibility / opacity, the parent link, world-matrix / bounds queries - and is
 *   NOT a container: it holds no transform of its own (attach children through Group, place a subtree
 *   through MatrixTransform / PositionAttitudeTransform / AutoTransform). Its boundingBox() answers in world
 *   space at any depth, by walking the parent chain.
 * - WHAT A NODE PASSES DOWN (the fold rules; the full table is in docs/guides/graphics.md):
 *   - visibility is a HARD GATE, not a folded value: an invisible node takes its whole subtree out of the
 *     collection, the ray walks and the scene's box (see isVisible);
 *   - opacity MULTIPLIES: scene x every ancestor x the node's own, clamped to [0, 1] at the drawn leaf
 *     (see opacity);
 *   - layers and drawOrder take the NEAREST declaration: a node that declares its own replaces what it
 *     inherited, and clearing goes back to inheriting (see setLayers / setDrawOrder).
 * - BOUNDS ARE CACHED PER NODE (see .ai/design/graphics-scene.md 4.3): the collection walk keeps each
 *   subtree's box in the node's OWN frame, so a camera move recomputes nothing and a culled subtree costs
 *   one transformed box instead of a walk. The cache lives by ANNOUNCEMENT: every built-in mutation
 *   (MatrixTransform::setMatrix / PositionAttitudeTransform / AutoTransform setters, Group::addChild /
 *   removeChild, the geometry setters) calls invalidateBounds(), and a node whose placement or extent is
 *   computed OUTSIDE those paths must call it too. A node that answers only in world space (an overridden boundingBox()) is left uncached - its
 *   ancestors compute from scratch, which is always sound (see subtreeBounds).
 * - THREAD [CONTENT THREAD] (default): node edits, the derived bounds/layer caches and every query belong to the
 *   content thread that owns the scene; a live node is not safe to read from another thread either, and a
 *   published `SceneSnapshotRef` is what a frame on another thread reads instead.
 */
class VN_GRAPHICS_API Node : public Object {
    VN_OBJECT_META_DECL;

  public:
    /** @brief Constructs a node: visible, fully opaque, unattached, with an identity of its own. */
    Node();
    ~Node();

  public:
    /** @brief Gets this node's identity.
     *
     * @details
     * - ALLOCATED AT CONSTRUCTION, released with the node, so the handle answers "gone" after the object dies. That
     *   is what lets a mirror or a backend plane that outlived the content tell "this row's content is gone" from
     *   "this address belongs to somebody else now" - an address is reused, a handle is not.
     * - THE NAME IS NOT THE IDENTITY (see name()): two nodes may share a name, and a rename keeps the identity.
     *
     * @return The node id; never null for a constructed node.
     */
    NodeId id() const noexcept;

    /** @brief Gets the node name.
     *
     * @return The name (empty when never set - names exist for lookup and debugging, not for identity).
     */
    String name() const;

    /** @brief Sets the node name.
     *
     * @param name New node name.
     */
    void setName(const String& name);

    /** @brief Gets whether this subtree is visible.
     *
     * @details
     * - This node's OWN flag, not a folded value: a hidden ancestor is not reported here, it is a gate
     *   applied while walking.
     * - The gate is absolute: an invisible node leaves the collection (nothing below draws), the ray walks
     *   (nothing below is pickable) and Scene::boundingBox (nothing below is measured).
     *
     * @return true when this node's own flag is set.
     */
    bool isVisible() const;

    /** @brief Sets whether this subtree is visible: false takes the whole subtree out of the picture.
     *
     * @details
     * - The "temporarily off" toggle (a hide, an LOD swap); "which part of the content this is" is the
     *   layer declaration instead, and the two are independent (see setLayers).
     * - The scene has the same switch at the top of the tree (Scene::setVisible).
     *
     * @param visible false hides this node and every node below it.
     */
    void setVisible(bool visible);

    /** @brief Gets the layers this subtree declares.
     *
     * @details
     * - This node's OWN declaration, not the resolved one: nullopt means "this node says nothing", so its
     *   subtree is in the layer its ancestors declared (kDefaultLayer when nobody did).
     * - Resolution happens once, in the collection walk - which is why there is no up-walking spelling
     *   here; "why was this not drawn" is asked by a pass and answered while collecting (see
     *   Scene::collectDrawItems and .ai/design/graphics-scene.md).
     *
     * @return The declared layer set, or nullopt when this node declares none.
     */
    std::optional<std::uint32_t> layers() const;

    /** @brief Declares which layers this subtree belongs to.
     *
     * @details
     * - A pass draws the content whose layers intersect its mask (see PassDesc::layer_mask) - this is
     *   how content is kept out of a pass that draws other layers (a shadow pass drawing only casters; two
     *   passes showing different parts of one scene). Independent of visibility.
     * - It covers the whole subtree and the NEAREST declaration wins, exactly like the state a StateNode
     *   passes down; clearLayers() goes back to inheriting.
     *
     * @param layers Layer set (0 means "in no layer", so no pass draws this subtree - a legal authoring
     *               state, not an error; a node that declares none is in kDefaultLayer).
     */
    void setLayers(std::uint32_t layers);

    /** @brief Withdraws this node's own layer declaration, so its subtree inherits its ancestors' again. */
    void clearLayers();

    /** @brief Gets the draw order this subtree declares.
     *
     * This node's OWN declaration (nullopt when it says nothing, so its subtree inherits - see setDrawOrder).
     *
     * @return The declared order, or nullopt when this node declares none.
     */
    std::optional<int> drawOrder() const;

    /** @brief Declares where this subtree's draws sit in the order of the pass that draws them.
     *
     * @details
     * - WITHIN one pass, and only there: a higher order is drawn LATER - how content that must land ON TOP
     *   (a selection outline, a decal, a highlight overlay) is expressed. It never moves content between
     *   passes: which passes exist and in what order they run is the recipe's (`PassDesc::order` /
     *   `PassStage`).
     * - The order is the OUTER sort key of the pass's draw list, so a declared order leapfrogs the default
     *   batches (order 1 is drawn after every draw at order 0, opaque or not); INSIDE one order the usual
     *   picture holds - opaque front-to-back, then transparent back-to-front (see
     *   Scene::collectDrawItems) - which keeps alpha ordering intact among content that shares it.
     * - It covers the whole subtree and the NEAREST declaration wins, like the layer declaration beside it;
     *   clearDrawOrder() goes back to inheriting.
     *
     * @param order Sort key of this subtree's draws inside one pass (0 is the default; higher = later).
     */
    void setDrawOrder(int order);

    /** @brief Withdraws this node's own draw-order declaration, so its subtree inherits again. */
    void clearDrawOrder();

    /** @brief Gets this node's OWN opacity multiplier in [0, 1].
     *
     * @details
     * - Not the folded value: a drawable's effective opacity is scene.opacity() x every ancestor's
     *   opacity() x its own (see DrawItem::opacity). Every factor is already in [0, 1] because each setter clamps,
     *   so the product is too.
     * - ZERO MEANS NOT DRAWN AND NOT PICKED: a subtree that folds to 0 emits no command and answers no ray - the
     *   collection and the pick apply the same rule, so a part faded all the way out is not a part that still
     *   catches clicks.
     * - The per-drawable half of the transparency INPUT: the material's alpha mode says what the product with
     *   the material's own alpha means (Opaque ignores it, Mask thresholds it, Blend blends it), so a shared
     *   material's alpha cannot fade every drawable that uses it on its own - the mode has to say so
     *   (graphics-material.md 2.7).
     *
     * @return This node's own multiplier.
     */
    float opacity() const;

    /** @brief Sets this node's own opacity multiplier; it multiplies down the subtree (see opacity()).
     *
     * @param opacity Multiplier in [0, 1]; a value outside the range is clamped (see opacity()).
     */
    void setOpacity(float opacity);

    /** @brief Gets the parent node.
     *
     * @return The parent, or null for a root node (a child does not own its parent).
     */
    rptr<Node> parent() const;

    /** @brief Computes the world-space bounding box of this subtree.
     *
     * @details
     * - Every node answers in world space: a Geometry's box is the bound of its vertex data transformed by
     *   the enclosing transform nodes; Group / MatrixTransform / PositionAttitudeTransform union their
     *   children's boxes (which are already world-space); base Node (never a renderable or container)
     *   answers empty.
     * - A view-dependent node (AutoTransform with auto-rotation or screen-space scaling) answers with a
     *   CONSERVATIVE box: its placement is a function of the camera, so boundingBox() covers every
     *   orientation instead of the one a particular camera happened to use.
     * - Visibility is NOT folded here - a hidden node still answers (the pure geometry query).
     *   Scene::boundingBox is the one that answers for the VISIBLE content: it prunes hidden subtrees at
     *   any depth.
     *
     * @return World-space AABB of this subtree.
     */
    virtual Aabbd boundingBox() const;

    /** @brief Gets the accumulated world matrix of this node.
     *
     * @details
     * - The product, from the scene root downwards, of every enclosing transform node's local matrix
     *   (identity for every other node); for a transform node it includes its own. For a leaf Geometry it
     *   places the local vertex data in world space.
     * - This is the VIEW-INDEPENDENT placement: a view-dependent node (AutoTransform with auto-rotation or
     *   screen-space scaling) is reported with the placement it has with no camera, while a collector resolves the
     *   value the node answers through viewPlacement() (see ViewPlacement.hpp).
     * - This walks the ancestor chain: a traversal should accumulate top-down with localTransformMatrix()
     *   (one product per node) instead of calling this once per node (one product per ancestor).
     *
     * @return World-space transform.
     */
    Mat4d worldMatrix() const;

    /** @brief Gets this node's own local matrix contribution (identity unless a transform node).
     *
     * @details
     * - Public so a traversal can accumulate world matrices top-down:
     *   `child_world = parent_world * child.localTransformMatrix()`.
     *
     * @return This node's local matrix.
     */
    virtual Mat4d localTransformMatrix() const;

    /** @brief Gets this node's PER-VIEW placement as a value, or null when its placement is view-independent.
     *
     * @details
     * - THE EXTENSION POINT for a node whose placement is a function of the camera (a billboard). Everything needed
     *   to resolve it is in the returned value (see ViewPlacement), so a collector that owns no node - the render
     *   world's rows, or a side that takes a draw list across a thread - resolves it from the view alone.
     * - The default answers null: the node is placed by localTransformMatrix(). `AutoTransform` answers a value whose
     *   declaredDependence() is View or ViewAndViewport depending on its configuration.
     * - IT KEEPS ITS IDENTITY UNTIL THIS NODE'S OWN FACTS CHANGE (`G4`): an implementation answers the
     *   SAME object while what the value carries is unchanged, so a publication can compare two rows' placements by
     *   identity (`RowOwn::Fold`) - the fold's answer cannot stand in for it, because two placements can fold to the
     *   same box. The value itself never changes, and a mutator that changes those facts rebuilds it AND announces
     *   (`invalidateBounds()` / `announceContentChange()`), which is what re-reads the row. Resolving it for a view is
     *   `localToWorldForView` (see ViewPlacement.hpp), which reads nothing but the value.
     *
     * @return The placement value, or null for a view-independent placement.
     */
    virtual sptr<const ViewPlacement> viewPlacement() const;

    /** @brief Announces that this subtree's bound may have changed.
     *
     * @details
     * - The collection caches every subtree's bound in the node's own frame, and a cached box is served
     *   until something announces a change: this bumps the node's stamp AND every ancestor's (a box unions
     *   its children's). A change ABOVE cannot stale a box below - a subtree box lives in the node's own
     *   frame (see subtreeBounds).
     * - One walk up the chain does both of this node's announcements: the bounds stamps above and the content epoch
     *   (see announceContentChange), because a moved subtree changes the cached boxes AND what a command would say.
     * - Every built-in mutation announces through it; a `Geometry` shape setter reaches it through its
     *   `bumpRevision()` (which also moves the shape revision). Code the engine cannot see that changes a local
     *   matrix or an extent must call it; a raw data writer announces bytes through `Buffer::setRevision()`.
     */
    void invalidateBounds() noexcept;

    /** @brief Announces that this subtree's CONTENT changed: what a collected command list depends on.
     *
     * @details
     * - A collected command list is a pure function of the graph (transforms, visibility, layers, opacity, draw order,
     *   per-view placements, material, program, state), so reusing one across frames is only sound while nothing
     *   changed.
     * - Nodes cannot reach their Scene (there is no back-pointer, deliberately), so the announcement climbs the PARENT
     *   CHAIN: this node and every ancestor increment their subtree epoch, which makes the ROOT answer "something
     *   below me changed". A Scene reads its own root's value (see Scene), so the announcement is scoped to the tree
     *   that owns the edited node - editing one scene does NOT throw away another scene's collected lists.
     * - Every built-in mutator that changes what a command would say announces through it - `invalidateBounds()`
     *   does too, since a moved subtree changes the commands, and a `Geometry` shape setter reaches it through
     *   `bumpRevision()`. A CUSTOM node whose state reaches its commands must call it; a raw data writer announces
     *   bytes through `Buffer::setRevision()`.
     * - The cost is one increment per ancestor: it is not a per-frame call, it is a per-EDIT call, and the mutators
     *   that move or resize content already pay the same walk in invalidateBounds().
     */
    void announceContentChange() noexcept;

    /** @brief Gets this subtree's content-announcement counter: how many edits the subtree has seen.
     *
     * @details
     * - This is the value a collected command list is validated against (see announceContentChange): every edit
     *   increments the edited node and every ancestor, so the ROOT's value covers the whole tree and a Scene compares
     *   its own root's value to decide whether its memo is stale.
     * - It says THAT something changed, not WHAT: it is a clock, not a revision of a particular property, so only
     *   compare values. Equal values mean nothing under this node was announced in between.
     * - The Scene's collection memo is the built-in consumer; the count is exposed because a host keeping its own
     *   per-subtree cache asks the same question ("is what I derived from this subtree still valid?").
     *
     * @return The subtree's announcement count (starts at 0 and only grows while the node is alive).
     */
    std::uint64_t contentEpoch() const noexcept;

    /** @brief Gets this subtree's box in THIS node's own frame, served from the per-node cache.
     *
     * @details
     * - "Own frame" is the frame this node's worldMatrix() maps to world: a container's box is its
     *   children's boxes transformed by each child's localTransformMatrix(), so a change above cannot
     *   stale the cache - only a change inside the subtree can, which invalidateBounds() announces.
     *
     * - A LEAF THAT KNOWS ITS OWN EXTENT OVERRIDES THIS (Geometry): the answer is in that
     *   leaf's frame, so a parent's cached union is invalidated by the same edit that invalidated the leaf.
     *   The default answers a Group's union and an empty plain Node; any other class returns nullopt, which
     *   tells the walk to fall back to its world-space boundingBox().
     *
     * @return The box (possibly genuinely empty), or nullopt when the subtree cannot be answered in this
     *         frame - what a custom leaf that overrides neither this nor a Group yields, and what a plain Node
     *         (no content, no children) avoids by answering empty. A nullopt answer tells the walk to compute
     *         from scratch, which stays sound for any node class.
     */
    virtual std::optional<Aabbd> subtreeBounds() const;

    /** @brief Gets the OR of every resolved layer in this subtree, served from the per-node cache.
     *
     * @details
     * - The value is an OVER-APPROXIMATION of what the subtree draws: it includes every node's resolved layer
     *   (the nearest declaration wins, `inherited_layers` when this node declares none), so a layer no drawable
     *   actually uses can be in the union. That can only miss a prune, never make one wrong.
     * - It is a CACHE, not a second layer field: it is derived, private and read-only. A walk may use it to skip
     *   a whole subtree only when `(union & mask) == 0`; a positive answer is not a decision to draw anything.
     * - The cache is valid at the layer epoch it was built at. A stale entry is recomputed here before it is
     *   returned, so an old union is never used to prune.
     * - Layers inherit by nearest declaration, so a declaration change can alter descendants as well as
     *   ancestors; the epoch covers both directions without the caller having to invalidate a path.
     *
     * @param inherited_layers Layers this node inherits from its ancestors (kDefaultLayer at the top).
     * @return OR of the resolved layers of this node and every node below it.
     */
    std::uint32_t subtreeLayerUnion(std::uint32_t inherited_layers) const;

    /** @brief Gets the two cache-recomputation counters of this node.
     *
     * @details
     * - The witnesses of the caches above, the way Geometry::localBoundsComputationCount() witnesses its
     *   data box: a steady scene recomputes nothing after the first collect, and a count that keeps rising
     *   while nothing announces a change means a stamp or an epoch is too eager.
     * - ONE entry rather than one accessor per cache: these are the engine's own observation holes, not
     *   vocabulary a host draws with, so the public face pays for one name and the next witness becomes a
     *   field instead of another method.
     * - Reading them does not disturb any cache: the counters only move when a cache is rebuilt.
     *
     * @return The counters since construction, by value.
     */
    NodeCacheStats cacheStats() const noexcept;

  private:
    NodeId id_;
    String name_;
    bool   visible_ = true;
    /// This node's own layer declaration, or nullopt when it says nothing and inherits (see setLayers).
    std::optional<std::uint32_t> layers_;
    /// This node's own draw order, or nullopt when it says nothing and inherits (see setDrawOrder).
    std::optional<int> draw_order_;
    float              opacity_ = 1.0f;
    rptr<Node>      parent_  = nullptr;

    // The content announcement count of THIS SUBTREE (see announceContentChange): every edit below increments this
    // node and every ancestor up to the root, so a Scene reads its root's value to learn that its content changed.
    // NOT atomic: graph edits and collection are single-threaded by contract, exactly like the bounds cache.
    std::uint64_t content_epoch_{ 0 };

    // The bounds cache (see invalidateBounds / subtreeBounds). Mutable for the same reason
    // Geometry::local_bounds_ is (see its note): collection is single-threaded by contract, and the
    // cache is a pure function of the stamps.
    std::uint64_t         bounds_stamp_{ 0 };      // Bumped by invalidateBounds() on this node and every ancestor.
    mutable Aabbd         cached_bounds_;          // Subtree box in this node's frame, valid at cached_stamp_.
    mutable std::uint64_t cached_stamp_{ 0 };     // bounds_stamp_ when the box was computed.
    mutable bool          cached_known_{ false }; // False until a recompute succeeded (or after one failed).

    // The subtree layer union cache (see subtreeLayerUnion). It is a pure function of the layer declarations
    // and the tree shape, not of geometry bytes, so it has its own epoch rather than sharing bounds_stamp_.
    mutable std::uint32_t cached_subtree_layers_{ 0 };   // OR of resolved layers in this subtree.
    mutable std::uint32_t cached_inherited_layers_{ 0 }; // Inherited value the union was computed with.
    mutable std::uint64_t cached_layer_epoch_{ 0 };     // layerEpoch() when the union was computed.
    mutable bool          cached_layer_known_{ false }; // False until the first recompute.

    // Both caches' recompute counters (see cacheStats): observability only, never read by a walk.
    mutable NodeCacheStats cache_stats_;

    // The root-scoped change observers: lazily allocated on a node that is observed as a tree root. The list holds
    // borrowed observer pointers; the observer's owner detaches it in its destructor (see ContentChange.hpp). The
    // out-of-line cell keeps the public Node layout unchanged.
    class ChangeObservers;
    void attachChangeObserver(detail::NodeChangeObserver& observer) const;
    void detachChangeObserver(detail::NodeChangeObserver& observer) const;
    void notifyChangeObservers(NodeId changed, bool visible_subtree) const noexcept;
    /**
     * @brief Bumps this subtree's bounds stamps and content epochs once per node, then signals observers once.
     *
     * @details
     * - One iterative walk resets every node's cache stamps without the per-node ancestor re-walk; observers of the
     *   root receive one `subtreeInvalidated()` call instead of one id per node (see Scene::invalidateContent).
     */
    void invalidateSubtree();
    mutable std::unique_ptr<ChangeObservers> change_observers_;

    friend class Group;
    friend class detail::NodeSubscription;
    friend class detail::ScenePublisher;
};

VN_GRAPHICS_NS_END
