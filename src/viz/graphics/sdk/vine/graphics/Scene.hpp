#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/Ptr.hpp>

#include "ContentId.hpp"
#include "DrawItem.hpp"
#include "Light.hpp"
#include "LightSet.hpp"
#include "Node.hpp"
#include "SceneSnapshotRef.hpp"
#include "View.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{
class ScenePublisher; // The derived side: baked rows, the per-view memo and the publication (src/ScenePublisher.hpp).
class SceneRows;      // The private test/diagnostic door onto those rows (see src/SceneRows.hpp).
}

using vn::geom::spatial::Aabbd;

class Camera;
class DrawBatchList;
class LightRig;
struct DrawItem;

/**
 * @brief What one Scene::publish() call answered.
 *
 * @details
 * - `Posted` means a new immutable snapshot became the scene's published answer.
 * - `Unchanged` means the current snapshot is still current (no new value was built).
 * - `InsideBatch` means an edit batch is open: the batch's edits are deliberately held back until its outermost
 *   endEdit(), and the previous snapshot stays the published answer (`Scene::beginEdit`).
 * - There is no `Refused`: a publication has nowhere to be refused, because nothing queues behind a bounded channel
 *   any more - the scene builds one immutable value and swaps it in.
 */
enum class ScenePublishStatus : std::uint8_t
{
    Posted,
    Unchanged,
    InsideBatch,
};

/**
 * @brief The result of one Scene::publish() call: what happened, and which publication is the answer.
 *
 * @details
 * - TWO FACTS, ONE VALUE: the status says whether a new publication was posted, and @ref snapshot is the
 *   publication that is the scene's answer AFTER the call - the new one when it was posted, the previous one when
 *   nothing moved, and the one the batch started from while a batch is open.
 * - A host that only needs "did the content move" reads the status; a host that drives its own frames takes
 *   @ref snapshot and hands it to the engine it draws through (see RenderEngine::bindSnapshot). Reading it is
 *   the only way to say WHICH publication a frame should draw, and that is what makes the handoff a value.
 */
struct VN_GRAPHICS_API ScenePublishResult {
    ScenePublishStatus status{ ScenePublishStatus::Unchanged };
    /// The publication that is the scene's answer after this call (empty before the first `Posted`).
    SceneSnapshotRef snapshot{};

    /**
     * @brief Returns whether this call published a new snapshot.
     *
     * @return true when @ref status is `Posted`.
     */
    bool posted() const noexcept
    {
        return status == ScenePublishStatus::Posted;
    }

    /**
     * @brief Returns the same answer as @ref posted, for a caller that tests the result directly.
     *
     * @return true when this call published a new snapshot.
     */
    explicit operator bool() const noexcept
    {
        return posted();
    }
};

/**
 * @brief Scene container owning one root subtree plus lights.
 *
 * @details
 * - Exactly one root node (an empty scene has no root and renders nothing), the scene's light sources, and
 *   the tree queries: bounding box, name-based search, render-command collection. Content is composed
 *   under the root through Group (typically a Group holding the world's top-level subtrees).
 * - THE AUTHORED SIDE ONLY. What the scene DERIVES - the baked rows a collection reads, the per-view list
 *   memo, the content epoch and the publication - lives in one `detail::ScenePublisher` this class delegates to,
 *   so the editing API never carries the lifetime rules of caches and snapshots it does not own.
 * - NOT A FRAME SOURCE. A frame draws a PUBLICATION (see publish() and RenderEngine::bindSnapshot), never the live
 *   tree: `collectDrawItems` below answers a caller that HOLDS the content (a query on the content thread), and
 *   the frame machinery reaches the same rows through the publication instead (a `DrawListSource` that reads an
 *   immutable snapshot). That is why this class implements no source interface - handing a frame a live scene is the
 *   one way an edit could reach a frame that is already being recorded.
 * - The root is a ROOT: the tree a scene renders is entered at a parentless node. setRoot() detaches a node
 *   that is still attached elsewhere, and a root attached elsewhere afterwards takes the scene out of the
 *   picture (see setRoot).
 * - THREAD [CONTENT THREAD] (default): a Scene, its nodes/lights, and its derived publisher state (edit batch,
 *   publication cache, per-view memo, content frame token) belong to ONE content thread - the role of the host
 *   thread that owns the scene and calls `RenderEngine::frame()` / `prepare()` (no dedicated thread exists).
 *   Editing AND reading the live tree (`boundingBox()`, `collectDrawItems()`, node/field getters), `publish()`,
 *   `setContentFrame()` and `invalidateContent()` all run there; another thread reading live content races the
 *   content thread's edits just as writing it does. Only the immutable `SceneSnapshotRef` produced by `publish()`
 *   may cross threads; two engines drawing the same scene need its content published by that owner, and concurrent
 *   edits, reads or frame announcements on one Scene are out of contract. (`Scene::setContentFrame` is announced by
 *   the engine's content half under the pass-table lock, on the thread that drives frames.)
 */
class VN_GRAPHICS_API Scene : public Object {
    VN_OBJECT_META_DECL;
    VN_DISABLE_COPY_MOVE(Scene);

  public:
    /** @brief Constructs an empty scene (no root, no lights), with an identity of its own. */
    Scene();
    ~Scene();

  public:
    /** @brief Gets this scene's identity.
     *
     * @details
     * - ALLOCATED AT CONSTRUCTION, released with the scene, so the handle answers "gone" after the object dies. A
     *   scene is the content root an engine's tables name ACROSS lifetimes (the publication channel keeps an
     *   override per scene, `RenderEngine::bindSnapshot`), and an address is reused: a handle is the only key that
     *   says "the scene that was here" from "somebody else at the same address".
     * - THE NAME IS NOT THE IDENTITY (see name()): two scenes may share a name, and a rename keeps the identity.
     *
     * @return The scene id; never null for a constructed scene.
     */
    SceneId id() const noexcept;

    /** @brief Gets the scene name.
     *
     * @return The name (empty when never set).
     */
    String name() const;

    /** @brief Sets the scene name.
     *
     * @param name New scene name.
     */
    void setName(const String& name);

    /** @brief Returns whether the whole scene is rendered.
     *
     * @return true when the scene is visible.
     */
    bool isVisible() const;

    /** @brief Sets whether the whole scene is rendered.
     *
     * @details
     * - ONE SWITCH, and every reader of the scene obeys it: the collection, the bounding box and the ray walks answer
     *   nothing while it is off, AND the publication a frame draws is empty (`publish` posts the empty picture on its
     *   next call) - the query and the picture cannot disagree about it.
     * - IT RELEASES NOTHING: the content keeps its GPU residency, so becoming visible again retransmits nothing
     *   (graphics-content-lifecycle.md F27 / F28). Use `releaseContent` to give residency back.
     *
     * @param visible false takes the whole scene out of the picture (see Node::setVisible for the gate).
     */
    void setVisible(bool visible);

    /** @brief Gets the scene-level opacity multiplier in [0, 1].
     *
     * @details
     * - The top of the opacity fold: a drawable's effective opacity multiplies this value with every
     *   node's own multiplier on the way down (see Node::opacity).
     *
     * @return The scene-level multiplier.
     */
    float opacity() const;

    /** @brief Sets the scene-level opacity multiplier in [0, 1] (see opacity() for the fold).
     *
     * @param opacity Multiplier in [0, 1]; a value outside the range is clamped (see Node::setOpacity).
     */
    void setOpacity(float opacity);

    /** @brief Gets the root node of the scene.
     *
     * @details
     * - A scene renders exactly one root subtree; content is composed under it through Group. Null for an
     *   empty scene (nothing is rendered).
     *
     * @return The scene root node, or null.
     */
    sptr<Node> root() const;

    /** @brief Sets the root node of the scene, detaching it from any tree it is still a child of.
     *
     * @details
     * - Replaces any previous root; content is composed by attaching subtrees under @p root (typically a
     *   Group) before rendering.
     * - A root must be a ROOT: a node that is still a child of some Group is detached from it first, the same
     *   way Group::addChild detaches a node from its old parent. "Set this as my root" therefore never means
     *   "render this subtree at another tree's transform".
     *
     * @note
     * - The reverse move is not undone: a root attached to another tree AFTER this call (Group::addChild) is
     *   no longer a root, so the scene draws nothing - collection and bounding box answer empty without
     *   serving the list memoised while the node was still a root (see collectDrawItems).
     * - A NEW ROOT IS A NEW PICTURE, and the derived state says so by IDENTITY: the rows, the list memo and the
     *   publication describe the tree they were built from, and a replaced tree is never served from the previous
     *   one's answer.
     *
     * @param root Root node to render; null empties the scene.
     */
    void setRoot(sptr<Node> root);

    /** @brief Finds a node by name (recursive search from the root).
     *
     * @param name Name to search for.
     * @return Found node, or null.
     */
    sptr<Node> findNode(const String& name) const;

    /** @brief Removes the root node, leaving an empty scene.
     *
     * Lights are unaffected; use clearLights() to drop them. The next publication is the EMPTY picture, and the content
     * that left keeps its residency until nothing names it (the backend's frame-end probe - see `publish`).
     */
    void clear();

    /** @brief Adds a light source to the scene.
     *
     * @details
     * - The scene keeps a reference. Passes rendering this scene light their content with the scene's
     *   lights (a draw packet announces them as values: DrawPacket::light_values).
     *
     * @param light Light to add.
     */
    void addLight(sptr<Light> light);

    /** @brief Removes a light source from the scene.
     *
     * @param light Light to remove (by pointer).
     */
    void removeLight(rptr<Light> light);

    /** @brief Removes all light sources. */
    void clearLights();

    /** @brief Adds a whole lighting rig: `scene.addLighting(LightRig::studio())`.
     *
     * @details
     * - The one-liner that makes a fresh scene lit instead of flat (the backends' ambient fallback is a
     *   visibility safety net, not a lighting decision); the lights already in the scene stay - use
     *   setLighting() to replace them.
     * - The entry point lives on the scene on purpose: the scene is what a host has in hand and what
     *   completion offers; it keeps the MECHANISM (adding lights) here while the POLICY (which lights)
     *   lives in the rig, mirroring ConsolePanel::setTheme(ConsoleTheme::dark()) in appfw.
     *
     * @param rig Rig whose lights are added.
     */
    void addLighting(const LightRig& rig);

    /** @brief Replaces the scene's lighting with @p rig: drops the current lights, then adds the rig's.
     *
     * @param rig Rig whose lights become the scene's lighting.
     */
    void setLighting(const LightRig& rig);

    /** @brief Gets the scene's light sources.
     *
     * @return The lights, in the order they were added.
     */
    const std::vector<sptr<Light>>& lights() const;

    /** @brief Returns whether the scene has at least one light source.
     *
     * @return true when at least one light is present.
     */
    bool hasLights() const;

    /**
     * @brief Gets the scene's lights as one immutable value, rebuilt only when a light or the list changed.
     *
     * @details
     * - ONE SET PER SCENE, NOT ONE PER PASS (`G10`): the scene owns the copy, every pass a frame describes holds
     *   the same shared value, and a steady frame copies nothing at all.
     * - THE CACHE KEY IS (LightId, revision) OF EVERY LIGHT, in order: a light's setters bump its revision (a light
     *   announces nothing on the graph, see Light::revision), and every list mutator DROPS the cached set because the
     *   list is the key's identity. A removed light's id is released and its slot may be reused with a new generation,
     *   so a stale key can never match a later light; a `setColor` reaches the next `describe` without a rebuild when
     *   nothing moved.
     * - The value is what a draw packet announces (`DrawPacket::light_values`); it is NOT a publication, and a
     *   frame that was already described keeps the set it was lit with.
     *
     * @return The shared set (never null; empty when the scene has no lights).
     */
    sptr<const LightSet> lightSet() const;

    /** @brief Computes the bounding box of the visible scene, as the picture with @p layer_mask sees it.
     *
     * @details
     * - THREAD [CONTENT THREAD]: reads the scene's live baked rows on the content thread and answers the current
     *   content, including inside an edit batch.
     * - Hidden content contributes nothing at any depth: an invisible node has no row, the same rule the collection
     *   and ray walks apply. Empty when the scene itself is hidden, has no root, the root is hidden, or the root is
     *   no longer a root (see setRoot).
     * - @p layer_mask selects like the collection does (see collectDrawItems): a drawn node whose
     *   resolved layers do not intersect the mask contributes nothing; a node that re-declares its layers
     *   counts under its own declaration (containers are structure); kAllLayers (the default) measures
     *   everything visible. A view-dependent placement contributes its conservative row `world_box`. The per-node
     *   query (Node::boundingBox) stays purely geometric - this is the scene's own fold, answering for what it
     *   would draw.
     *
     * @param layer_mask Layers this query measures (see Node::setLayers).
     * @return World-space AABB of the selected visible content (empty when there is none).
     */
    Aabbd boundingBox(std::uint32_t layer_mask = kAllLayers) const;

    /** @brief Collects render commands for @p camera, as a picture of the camera's aspect sees it.
     *
     * @details
     * - THREAD [CONTENT THREAD]: collects from the live content on the content thread (a query for a host that holds the content); a frame draws published
     *   snapshots instead.
     * - ONE COLLECTION, ONE ENTRY, ONE RULE. The list is SELECTED from the scene's current publication with the same
     *   `selectSnapshot` a frame's source runs (layer prune, frustum test against the camera's picture shape, and the
     *   one ordering below) - there is no second walk over the live rows. It is handed over SHARED: the passes of one
     *   frame draw the same commands, so copying the list per pass charged an sptr increment per command plus
     *   a memcpy on every pass of every frame, for a list nobody was going to change. A caller that must change
     *   something copies what it needs (`*list`) - which is what makes the cost of a copy an explicit statement
     *   instead of an accident of which overload was called.
     * - The order: the content's declared draw order first (Node::setDrawOrder - higher is drawn later), and inside
     *   one order the picture the collection has always produced - opaque front-to-back, then transparent
     *   back-to-front.
     * - The list is immutable by contract and stays valid until the scene changes or the content frame ends (see
     *   setContentFrame): do not hold it past the frame it was collected in.
     * - INSIDE AN EDIT BATCH the answer is the picture the batch started from, exactly as Scene::publish reports it:
     *   one publication per batch is the contract a frame rests on, and this query says the same thing.
     * - A root that is no longer a root (it was attached under another Group after setRoot) takes the scene out
     *   of the picture: the empty list is answered, never the list memoised while the node was still a root.
     *
     * @param camera Camera used for culling/ordering. Its own aspect is the picture's shape (see Camera - one
     *               camera, one picture shape), and the memo matches on the whole camera value it was built with, so
     *               a camera whose shape or basis changes gets its own selection.
     * @param layer_mask Layers this picture draws (see Node::setLayers); part of the memo's key, because two passes
     *                   drawing the same view with different masks do NOT draw the same list.
     * @param viewport   Device-pixel rectangle this picture lands in, or null when the caller cannot state one.
     *                   A view-dependent node (AutoTransform) uses it for screen-space scaling, and keeps its
     *                   authored values when it is absent. It joins the memo's key only when the collected list
     *                   contains a node that declared ViewDependence::ViewAndViewport.
     * @return The shared list of collected render commands (empty when there is nothing to draw).
     */
    std::shared_ptr<const std::vector<DrawItem>>
    collectDrawItems(rptr<const Camera> camera, std::uint32_t layer_mask = kAllLayers, rptr<const Viewport> viewport = nullptr) const;

    /** @brief Collects the commands for one explicit view (the primary entry point).
     *
     * @details
     * - THREAD [CONTENT THREAD]: collects from the live content on the content thread and may reuse the per-frame memo; only the returned immutable list
     *   may cross threads.
     * - The same rules as the camera overload; the caller states the view as one value: the camera snapshot, the
     *   device-pixel area and the layers to draw (see View). A host that drives a pass itself collects this way,
     *   without owning a Camera.
     * - The memo key is the whole camera value (projection, view, eye, target, up, present), the layer mask, the
     *   publication identity and - when the list declares ViewAndViewport - the viewport: two views that look
     *   differently, select different layers or resolve different rectangles get their own lists.
     *
     * @param view The view this picture is collected for.
     * @return The shared list of collected render commands (empty when there is nothing to draw).
     */
    std::shared_ptr<const std::vector<DrawItem>> collectDrawItems(const View& view) const;

    /**
     * @brief Collects the batch selection for one explicit view (the batch-path content query).
     *
     * @details
     * - THREAD [CONTENT THREAD]: selects from the scene's current publication like @ref collectDrawItems, but emits
     *   the compact batch list (recipes + records + ordered batches) a batch-capable backend executes.
     * - It answers null when the view must use the legacy path (instanced content in this version), exactly like
     *   `DrawListSource::collectDrawBatches`; callers then fall back to @ref collectDrawItems.
     * - This query builds the selection directly; frames use the memoised `DrawListSource::collectDrawBatches`.
     *
     * @param view The view this picture is collected for.
     * @return The batch list, or null when the view needs legacy commands.
     */
    std::shared_ptr<const DrawBatchList> collectDrawBatches(const View& view) const;

    /**
     * @brief Publishes the scene's current rows as an immutable snapshot, or answers why it did not.
     *
     * @details
     * - THREAD [CONTENT THREAD]: folds the live tree into one immutable snapshot on the content thread; the returned SceneSnapshotRef is the immutable
     *   value that may cross threads.
     * - The ONE explicit publication entry. It brings the rows up to date (boxes and material values included),
     *   builds the chunked snapshot (sharing unchanged chunks with the previous one), and makes it the answer a
     *   frame's published-snapshot source reads.
     * - Inside an edit batch it answers `InsideBatch` and leaves the previous snapshot in place: a frame that lands
     *   mid-batch draws the state the batch started from, and the whole batch lands with the publication after the
     *   outermost `endEdit()`.
     * - A second call with nothing changed answers `Unchanged`; no new snapshot is built and the previous one stays.
     * - A scene that draws nothing - no root, a root that is no longer a root, or `setVisible(false)` - publishes the
     *   EMPTY picture: there is no "stale last picture" state, because the readers that answer "nothing to draw" are
     *   the same flag the table is built under.
     * - The answer CARRIES the publication (see @ref ScenePublishResult::snapshot): a host that drives its own frames
     *   hands that value to the engine it draws through (`RenderEngine::bindSnapshot`), and a frame then draws exactly
     *   the picture that was published - not whatever the content happened to say when the frame ran.
     *
     * @return The status and the publication that is the scene's answer afterwards (see @ref ScenePublishResult).
     */
    ScenePublishResult publish();

    /**
     * @brief Gets the publication this scene last posted (see publish()): the picture a frame draws by default.
     *
     * @details
     * - THREAD [CONTENT THREAD]: reads the scene publisher on the content thread; the returned handle is immutable and may be read from other threads once
     *   taken.
     * - THE VALUE A FRAME TAKES, NOT A LIVE HANDLE: a frame built after this call draws exactly this publication, and a
     *   later publish never changes what a frame already built draws - which is why publishing needs no ordering rule
     *   and no bind (`RenderEngine::bindSnapshot` is the explicit override for a host that wants another picture).
     * - It is the same handle `publish()` answers with: empty before the first `Posted`, and inside an edit batch it is
     *   the publication the batch started from.
     *
     * @return The published publication, or an empty handle when nothing was posted yet.
     */
    SceneSnapshotRef publishedSnapshot() const;

    /** @brief Opens the content frame the collected-command memo belongs to (and ages what nothing asked for).
     *
     * @details
     * - THREAD [CONTENT THREAD]: announces the engine content half's frame token on the content thread (the engine takes the pass-table lock for the walk);
     *   a scene shared by engines is serialized by its owner.
     * - The engine announces one content frame per rendered frame. Within a frame, every pass drawing this scene
     *   through the same camera shares one selection; ACROSS frames the list is reused for as long as this scene's
     *   publication does not change (a publication is rebuilt exactly when the graph, a box or a value moved - see
     *   `publish`), so a static scene costs one selection when it changes, not one per frame.
     * - The announcement is scoped to the root subtree: editing another scene never ends this scene's memo.
     * - An entry nothing asked for in the previous frame is dropped here, which is what keeps the memo bounded by the
     *   views actually drawn instead of growing with the frame count.
     * - Nothing is memoised until a frame has been opened, so a caller that drives the collection itself keeps the
     *   plain "select on every call" behaviour.
     * - Idempotent: announcing the same token again does nothing, so any number of passes may announce it.
     * - CONTENT THREAD ONLY (see the class note): the token and memo live in the scene's derived state, so a scene
     *   shared by two engines is still driven by ONE content thread (or serialised by its owner).
     *
     * @param frame Opaque frame token; the same token means the same frame.
     */
    void setContentFrame(std::uint64_t frame);

    /** @brief Drops the memoised collected commands.
     *
     * @details
     * - THREAD [CONTENT THREAD]: drops the content-side memo on the content thread; the next collection recomputes.
     * - The scene invalidates itself when its own folded opacity changes and every built-in node mutator announces
     *   one too (see Node::announceContentChange) - while the ROOT and the scene's own VISIBILITY are read where the
     *   derived table is built, so neither needs an announcement. What this call reaches is the edit no setter could
     *   see: a custom node's own state or a hand-built geometry change. Call it after such an edit - it is the ONLY
     *   way the collection learns about it.
     * - The next publication rebuilds the derived table once. Stream caches (`DerivedStreamCache`,
     *   `Geometry::localBounds`) remain keyed by the exact source stream identity, so a byte change outside
     *   `Buffer::Edit` still follows Buffer's contract (`bumpRevision` / `setRevision`). The built-in setters already
     *   announce themselves; this call is for what they could not see.
     */
    void invalidateContent();

    /** @brief Opens an EDIT BATCH: every edit until endEdit() lands as ONE publication.
     *
     * @details
     * - THREAD [CONTENT THREAD]: opens an edit batch on the content thread; a batch delimits visibility, not a transaction.
     * - WHAT A BATCH IS FOR: work that is only meaningful as a whole. A robot's joint state is the case it exists for -
     *   seventy poses that describe one configuration - and a frame that rendered half of them would be a WRONG picture,
     *   not an unfinished one. Inside a batch the derived table is not brought up to date - no reader asks for it, since
     *   the collection answers the previous publication - and the version a MIRROR compares stays where it was: a frame
     *   that lands in the middle publishes nothing and draws the state the batch started from, and the whole batch lands
     *   in the frame that follows endEdit() as ONE publication (one `RowsReplaced`, not one per edit).
     * - NESTED BATCHES COUNT: only the outermost endEdit() releases the version, so a helper that opens its own batch
     *   composes with the caller's.
     * - IT COVERS EXACTLY WHAT THE RENDER SIDE SEES. WHAT A FRAME WOULD DRAW stays held back - `collectDrawItems`
     *   answers the previous publication, the same value `publish()` reports mid-batch - while the GEOMETRIC queries
     *   stay live: picking, `boundingBox()` and `fitToScreen()` answer about the content as it is now, batch or not,
     *   and the scene's own memo keeps working. What is held back is the publication itself: the answer stays the one
     *   the batch started from.
     * - Nothing here is a transaction: a batch cannot fail and it does not roll back. It bounds WHAT A FRAME CAN SEE,
     *   which is the guarantee a picture needs.
     *
     * @warning One thread: the scene is the content thread's (see `.ai/design/graphics-threading.md`), and a batch is
     *          a bracket in that thread's own program order - end it before the frame that must show the batch.
     *
     * @note Pair it with endEdit(). `Scene::Edit` is the scoped spelling, when an early return is possible.
     */
    void beginEdit();

    /**
     * @brief Closes an edit batch (see beginEdit()); the outermost one lets the next frame publish the whole thing.
     *
     * @details
     * - THREAD [CONTENT THREAD]: closes an edit batch on the content thread; the next publication outside it lands the
     *   whole batch.
     */
    void endEdit();

    /** @brief A scoped edit batch: `{ Scene::Edit batch(scene); ... }` */
    class Edit
    {
      public:
        /** @brief Opens the batch on @p scene.
         *
         * @param scene The scene to bracket (borrowed: it must outlive this guard).
         */
        explicit Edit(Scene& scene)
          : scene_(scene)
        {
            scene_.beginEdit();
        }

        /** @brief Closes it, however the scope was left. */
        ~Edit()
        {
            scene_.endEdit();
        }

        Edit(const Edit&)            = delete;
        Edit& operator=(const Edit&) = delete;

      private:
        Scene& scene_;
    };

    /** @brief Gets how many times the tree was walked to collect commands.
     *
     * @return The walk count since construction.
     */
    std::uint64_t contentCollectCount() const noexcept;

    /** @brief Gets how many collected lists came from the frame's memo.
     *
     * @return The reuse count since construction.
     */
    std::uint64_t contentCollectReuseCount() const noexcept;

    /** @brief Gets how many times the graph was BAKED or incrementally brought up to date (see detail::ScenePublisher).
     *
     * @details
     * - The bake is the half of a collection that only depends on the graph: placements, world boxes and folded
     *   state, in walk order. It is built once when the root is adopted and refreshed incrementally when the root
     *   subtree announces a change, then reused by every view meanwhile, so "one bake, N collects" is the steady
     *   state of a moving camera over a static scene.
     *
     * @return The bake/refresh count since construction.
     */
    std::uint64_t contentBakeCount() const noexcept;

  private:
    /** @brief Whether this scene still has a root that is a ROOT: non-null and without a parent.
     *
     * @details
     * - The one predicate behind "this scene is a picture": a root attached to another tree is not this
     *   scene's root any more, so the picture is empty (see setRoot).
     *
     * @return true when the scene has a parentless root.
     */
    bool hasRootedRoot() const;

    /** @brief Ends the cached light set: the list it was built for is not the list any more (see lightSet). */
    void invalidateLightSet() noexcept;

  private:
    friend class detail::ScenePublisher; // the derived side reads the authored tree and owns the publication state
    friend class detail::SceneRows;      // tests read the immutable snapshot through this private door

  private:
    SceneId               id_; // This scene's identity (see id()): a handle, not an address.
    String                name_;
    bool                  visible_ = true;
    float                 opacity_ = 1.0f;
    sptr<Node>            root_;
    std::vector<sptr<Light>> lights_;
    /// The shared light value and the (LightId, revision) pairs it was built for (see lightSet). Mutable: a describe,
    /// a collect and a publish all read the same cached answer, and none of them edits the scene. Every list mutator
    /// drops it (`invalidateLightSet`): a removed light's id is released and the list is the key's identity.
    mutable sptr<const LightSet>                           light_set_{};
    mutable std::vector<std::pair<LightId, std::uint64_t>> light_key_{};

    /// The derived side (see detail::ScenePublisher): the baked rows, the per-view memo and the publication. Created
    /// by the constructor, which is also why this class' constructor and destructor are out of line.
    std::unique_ptr<detail::ScenePublisher> publisher_;
};

VN_GRAPHICS_NS_END
