#include <vine/graphics/Scene.hpp>

#include "LayerEpoch.hpp"
#include "ScenePublisher.hpp"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include <typeinfo>

#include <vine/graphics/AutoTransform.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/LightRig.hpp>
#include <vine/graphics/DrawItem.hpp>

#include "DerivedStreamCache.hpp"

VN_GRAPHICS_NS_BEGIN

VN_OBJECT_META_IMPL(Scene, vn::Object);

// The collector's internals: the frustum, the per-pass bound cache, the folded inherited state and the baked half of
// a collection. Named `detail` (not an anonymous namespace) because Scene's header forward-declares the bake type -
// nothing outside this translation unit names any of them.
namespace detail
{

/**
 * @brief Recursively finds a node by name.
 *
 * @param node Root node to search.
 * @param name Name to find.
 * @return Matching node, or null.
 */
sptr<Node> findNodeRecursive(const sptr<Node>& node, const String& name)
{
    if (node == nullptr) {
        return sptr<Node>();
    }
    if (node->name() == name) {
        return node;
    }
    if (const auto* group = obj_cast<Group>(node.get())) {
        for (const auto& child : group->children()) {
            sptr<Node> found = findNodeRecursive(child, name);
            if (found != nullptr) {
                return found;
            }
        }
    }
    return sptr<Node>();
}

/**
 * @brief Unions the world-space boxes of a subtree's VISIBLE content the @p layer_mask selects.
 *
 * The scene's box answers for what it would DRAW (see Scene::boundingBox), so an invisible node prunes
 * its whole subtree - the same rule the draw list's build (bakeSubtree in DrawListBake) and the ray walks
 * (RayIntersection) apply. The layers fold down (nearest declaration wins) and the mask is tested where
 * a box is contributed (the drawn node), like the collection: a container stands for structure and is
 * never pruned by the mask. Every other node answers through its own boundingBox(), which stays the
 * purely GEOMETRIC query (see Node::boundingBox) - the selection is this query's own fold, not a change
 * to what a node says about itself. A billboard (AutoTransform) is answered by its own conservative box
 * before the Group recursion: its orientation depends on the drawing camera, so a per-view box here
 * would make the scene bound depend on which pass looked last.
 *
 * @param node             Subtree root to measure.
 * @param inherited_layers Layers @p node inherits from its ancestors (kDefaultLayer at the top).
 * @param layer_mask       Layers this query measures (see Node::setLayers).
 * @return World-space union of the selected visible content, empty when nothing in it is selected.
 */
Aabbd visibleWorldBox(const Node& node, std::uint32_t inherited_layers, std::uint32_t layer_mask,
                      detail::DerivedStreamCache* cache)
{
    if (!node.isVisible()) {
        return Aabbd::empty();
    }
    if ((node.subtreeLayerUnion(inherited_layers) & layer_mask) == 0) {
        return Aabbd::empty();
    }
    const std::uint32_t layers = node.layers().value_or(inherited_layers);
    if (const auto* billboard = obj_cast<AutoTransform>(&node)) {
        // A billboard's world box depends on the camera that draws it. Its own answer is the conservative
        // sphere-box, which is a superset of every orientation (and of every layer selection) - a scene
        // bound may be too large, never too small.
        return billboard->boundingBox();
    }
    if (const auto* group = obj_cast<Group>(&node)) {
        Aabbd box = Aabbd::empty();
        for (const auto& child : group->children()) {
            const Aabbd child_box = visibleWorldBox(*child, layers, layer_mask, cache);
            if (child_box.isValid()) {
                box.expandBy(child_box);
            }
        }
        return box;
    }
    // The content selection, taken where the box is contributed (the drawn node): a container stands
    // for structure, so the mask never prunes it (see Scene::collectDrawItems).
    if ((layers & layer_mask) == 0) {
        return Aabbd::empty();
    }
    if (cache != nullptr && typeid(node) == typeid(Geometry)) {
        return detail::derivedGeometrySubtreeBounds(static_cast<const Geometry&>(node), *cache).transformed(node.worldMatrix());
    }
    return node.boundingBox();
}



} // namespace

Scene::Scene()
  : id_(ContentRegistry::instance().allocate<SceneTag>())
  , publisher_(std::make_unique<detail::ScenePublisher>(*this))
{}

Scene::~Scene()
{
    // The id leaves with the scene: a table that still names it afterwards reads "gone" instead of resolving to
    // whatever occupies the same address next (see ContentId.hpp and PublicationStore's binding key).
    ContentRegistry::instance().release(id_.handle());
}

SceneId Scene::id() const noexcept
{
    return id_;
}

String Scene::name() const
{
    return name_;
}

void Scene::setName(const String& name)
{
    name_ = name;
}

bool Scene::isVisible() const
{
    return visible_;
}

void Scene::setVisible(bool visible)
{
    if (visible_ == visible) {
        return; // no content change: keep the frame's memo usable
    }
    visible_ = visible;
    // NO ANNOUNCEMENT, AND NO WALK. The flag is read where the derived table is built (ScenePublisher::ensureRows), so
    // hiding a scene empties its next publication by the same call that would have rebuilt it, and showing it again
    // rebuilds from the tree that never left - while an announcement here would invalidate every node's box for a
    // switch no node states.
}

float Scene::opacity() const
{
    return opacity_;
}

void Scene::setOpacity(float opacity)
{
    // Clamped where it is authored, like Node::setOpacity: the fold is a product of fractions, and a
    // multiplier outside the range has no meaning the picture could express.
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    if (opacity_ == opacity) {
        return; // no content change: keep the frame's memo usable
    }
    opacity_ = opacity;
    // The scene multiplier is the root fold's parent-opacity input (see ScenePublisher::ensureRows), so the next
    // publication re-folds in place; no node cache or announcement is involved.
}

sptr<Node> Scene::root() const
{
    return root_;
}

void Scene::setRoot(sptr<Node> root)
{
    if (root_ == root && (root == nullptr || root->parent() == nullptr)) {
        return; // no content change: keep the frame's memo usable
    }
    // A root must be a ROOT (see the class note): a node that is still a child of a Group is detached first,
    // exactly like Group::addChild detaches from the old parent. Without this, "set this as my root" would
    // silently render the subtree at another tree's transform. Only Groups own children, so the cast is the
    // same one Group::addChild uses to reach an old parent.
    if (root != nullptr && root->parent() != nullptr) {
        if (auto* old_parent = obj_cast<Group>(root->parent())) {
            old_parent->removeChild(root.get());
        }
    }
    root_ = std::move(root);
    detail::announceLayerChange();
    // NO CONTENT ANNOUNCEMENT: the derived table records WHICH root it describes (`ScenePublisher::baked_root_`), so
    // the swap is caught by identity on the next collect - and announcing on the new tree would invalidate every box
    // of a tree that is only now being adopted.
}

bool Scene::hasRootedRoot() const
{
    return root_ != nullptr && root_->parent() == nullptr;
}

sptr<Node> Scene::findNode(const String& name) const
{
    if (root_ != nullptr) {
        return detail::findNodeRecursive(root_, name);
    }
    return sptr<Node>();
}

void Scene::clear()
{
    if (root_ == nullptr) {
        return;
    }
    // The table follows the root by IDENTITY (see ScenePublisher::ensureRows): dropping the share here is all it takes
    // for the next collect to answer an empty picture, and the publication cache is reset then.
    root_.reset();
    detail::announceLayerChange();
}

void Scene::invalidateLightSet() noexcept
{
    // THE LIST IS THE CACHE'S IDENTITY: a list mutator is the one moment a removed light's id is released and its slot
    // may be reused. Dropping the cached answer here keeps the cache a statement about the list it was built from; the
    // key itself is `(LightId, revision)`, so a stale id can never resolve to a later light either (see ContentId.hpp).
    light_set_.reset();
    light_key_.clear();
}

void Scene::addLight(sptr<Light> light)
{
    if (light == nullptr) {
        return;
    }
    lights_.emplace_back(std::move(light));
    invalidateLightSet();
}

void Scene::removeLight(rptr<Light> light)
{
    if (light == nullptr) {
        return;
    }
    auto it = std::find_if(lights_.begin(), lights_.end(), [light](const sptr<Light>& ptr) { return ptr.get() == light; });
    if (it != lights_.end()) {
        lights_.erase(it);
        invalidateLightSet();
    }
}

void Scene::clearLights()
{
    lights_.clear();
    invalidateLightSet();
}

void Scene::addLighting(const LightRig& rig)
{
    rig.addTo(*this);
}

void Scene::setLighting(const LightRig& rig)
{
    clearLights();
    rig.addTo(*this);
}

const std::vector<sptr<Light>>& Scene::lights() const
{
    return lights_;
}

bool Scene::hasLights() const
{
    return !lights_.empty();
}

sptr<const LightSet> Scene::lightSet() const
{
    // THE KEY IS THE LIST ITSELF, AS IDENTITY + REVISION: a light's setters write fields in place (nothing on the graph
    // announces it), so the revision is what tells "the same eight lights" from "the same eight lights, one recoloured".
    // THE IDENTITY IS THE LIGHT'S OWN HANDLE (LightId), not its address: a removed light's id is released, so a stale
    // entry can never match a later light built in the same block (see ContentId.hpp).
    // A LIST EDIT IS NOT COMPARED AT ALL: every mutator dropped this cache (see invalidateLightSet).
    // The comparison walks the list on every ask - the copy it replaces walked and copied the same values.
    bool unchanged = light_set_ != nullptr && light_key_.size() == lights_.size();
    for (std::size_t index = 0; unchanged && index < lights_.size(); ++index) {
        const Light* light = lights_[index].get();
        const LightId id   = light != nullptr ? light->id() : LightId{};
        unchanged          = light_key_[index].first == id &&
                             light_key_[index].second == (light != nullptr ? light->revision() : 0U);
    }
    if (!unchanged) {
        std::vector<LightValue> values;
        values.reserve(lights_.size());
        light_key_.resize(lights_.size());
        for (std::size_t index = 0; index < lights_.size(); ++index) {
            const Light* light = lights_[index].get();
            // A null entry keeps its slot as the default disabled light, exactly as the per-pass copy did.
            values.push_back(light != nullptr ? light->value() : LightValue{});
            light_key_[index] = { light != nullptr ? light->id() : LightId{}, light != nullptr ? light->revision() : 0U };
        }
        light_set_ = LightSet::create(std::move(values));
    }
    return light_set_;
}

Aabbd Scene::boundingBox(std::uint32_t layer_mask) const
{
    if (!visible_ || !hasRootedRoot()) {
        return Aabbd::empty();
    }
    detail::DerivedStreamCache*          cache = publisher_ != nullptr ? &publisher_->derivedCache() : nullptr;
    const detail::ScopedDerivedStreamCache context(cache);
    return detail::visibleWorldBox(*root_, kDefaultLayer, layer_mask, cache);
}

std::shared_ptr<const std::vector<DrawItem>>
Scene::collectDrawItems(rptr<const Camera> camera, std::uint32_t layer_mask, const Viewport* viewport) const
{
    if (camera == nullptr) {
        // The empty answer, shared rather than built: a caller with no camera asks for nothing.
        return detail::noCommands();
    }
    // The camera overload states the same view as the value overload: one camera snapshot, the rectangle the caller
    // could state, and the layers to draw (see View).
    View view;
    view.camera     = CameraSnapshot::of(*camera);
    view.viewport   = viewport != nullptr ? *viewport : Viewport{};
    view.layer_mask = layer_mask;
    return collectDrawItems(view);
}

std::shared_ptr<const std::vector<DrawItem>> Scene::collectDrawItems(const View& view) const
{
    // THE QUESTION BELONGS TO THE DERIVED SIDE (see detail::ScenePublisher): this scene's baked rows, its memo key
    // and its edit batch are what the answer depends on, and none of them is authored content.
    return publisher_->collectDrawItems(view);
}

std::shared_ptr<const DrawBatchList> Scene::collectDrawBatches(const View& view) const
{
    return publisher_->collectDrawBatches(view);
}

ScenePublishResult Scene::publish()
{
    return publisher_->publish();
}

SceneSnapshotRef Scene::publishedSnapshot() const
{
    return publisher_->publishedSnapshot();
}

void Scene::beginEdit()
{
    publisher_->beginEdit();
}

void Scene::endEdit()
{
    publisher_->endEdit();
}

void Scene::setContentFrame(std::uint64_t frame)
{
    publisher_->setContentFrame(frame);
}

void Scene::invalidateContent()
{
    publisher_->invalidateContent();
}

std::uint64_t Scene::contentCollectCount() const noexcept
{
    return publisher_->collectCount();
}

std::uint64_t Scene::contentCollectReuseCount() const noexcept
{
    return publisher_->reuseCount();
}

std::uint64_t Scene::contentBakeCount() const noexcept
{
    return publisher_->bakeCount();
}

VN_GRAPHICS_NS_END
