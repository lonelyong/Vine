#include <vine/graphics/Node.hpp>

#include <algorithm>
#include <typeinfo>
#include <vector>

#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>

#include "ContentChange.hpp"
#include "LayerEpoch.hpp"

VN_GRAPHICS_NS_BEGIN

VN_OBJECT_META_IMPL(Node, vn::Object);

/** @brief Root-scoped observer list; allocated only on a node observed as a scene root. */
class Node::ChangeObservers
{
  public:
    std::vector<detail::NodeChangeObserver*> observers{};
};

void Node::attachChangeObserver(detail::NodeChangeObserver& observer) const
{
    if (change_observers_ == nullptr) {
        change_observers_ = std::make_unique<ChangeObservers>();
    }
    std::vector<detail::NodeChangeObserver*>& list = change_observers_->observers;
    if (std::find(list.begin(), list.end(), &observer) == list.end()) {
        list.push_back(&observer);
    }
}

void Node::detachChangeObserver(detail::NodeChangeObserver& observer) const
{
    if (change_observers_ == nullptr) {
        return;
    }
    std::vector<detail::NodeChangeObserver*>& list = change_observers_->observers;
    list.erase(std::remove(list.begin(), list.end(), &observer), list.end());
    if (list.empty()) {
        change_observers_.reset();
    }
}

namespace detail
{

NodeSubscription::NodeSubscription(Node& root, NodeChangeObserver& observer) noexcept
  : root_(&root)
  , observer_(&observer)
{}

NodeSubscription NodeSubscription::attach(Node& root, NodeChangeObserver& observer)
{
    NodeSubscription subscription(root, observer);
    root.attachChangeObserver(observer);
    return subscription;
}

NodeSubscription::NodeSubscription(NodeSubscription&& other) noexcept
  : root_(other.root_)
  , observer_(other.observer_)
{
    other.root_     = nullptr;
    other.observer_ = nullptr;
}

NodeSubscription& NodeSubscription::operator=(NodeSubscription&& other) noexcept
{
    if (this != &other) {
        if (root_ != nullptr && observer_ != nullptr) {
            root_->detachChangeObserver(*observer_);
        }
        root_     = other.root_;
        observer_ = other.observer_;
        other.root_     = nullptr;
        other.observer_ = nullptr;
    }
    return *this;
}

NodeSubscription::~NodeSubscription()
{
    if (root_ != nullptr && observer_ != nullptr) {
        root_->detachChangeObserver(*observer_);
    }
}

} // namespace detail

void Node::notifyChangeObservers(const NodeId changed, const bool visible_subtree) const noexcept
{
    if (change_observers_ == nullptr) {
        return;
    }
    // The callback only records @p changed (see NodeChangeObserver): observers are borrowed, and the owner detaches
    // them explicitly. No callback runs from this node's destructor.
    for (detail::NodeChangeObserver* const observer : change_observers_->observers) {
        if (observer != nullptr) {
            observer->nodeChanged(changed, visible_subtree);
        }
    }
}

void Node::invalidateBounds() noexcept
{
    // A moved subtree changes BOTH what the cached boxes answer and what a collected command would say. This node's
    // box and every ancestor's union may now be stale, and the content announcement must reach the root as well, so
    // ONE walk up the chain does both. Only UP: a subtree box lives in the node's own frame (see subtreeBounds), so
    // nothing below this node depended on what changed here.
    Node* root          = this;
    bool chain_visible = true;
    for (Node* node = this; node != nullptr; node = node->parent_) {
        root = node;
        ++node->content_epoch_;
        ++node->bounds_stamp_;
        chain_visible = chain_visible && node->visible_;
    }
    root->notifyChangeObservers(id_, chain_visible);
}

void Node::announceContentChange() noexcept
{
    // Scoped to the ROOT SUBTREE, not the process: every ancestor carries a count of the edits below it, so a Scene
    // reading its root's value learns about its own content only. A node still cannot reach its Scene (there is no
    // back-pointer, deliberately); the root is the value both ends can see.
    Node* root          = this;
    bool chain_visible = true;
    for (Node* node = this; node != nullptr; node = node->parent_) {
        root = node;
        ++node->content_epoch_;
        chain_visible = chain_visible && node->visible_;
    }
    root->notifyChangeObservers(id_, chain_visible);
}

void Node::invalidateSubtree()
{
    std::vector<Node*> pending;
    pending.push_back(this);
    while (!pending.empty()) {
        Node* const node = pending.back();
        pending.pop_back();
        ++node->bounds_stamp_;
        ++node->content_epoch_;
        if (const auto* group = obj_cast<Group>(node)) {
            for (const auto& child : group->children()) {
                if (child != nullptr) {
                    pending.push_back(child.get());
                }
            }
        }
    }
    if (change_observers_ == nullptr) {
        return;
    }
    for (detail::NodeChangeObserver* const observer : change_observers_->observers) {
        if (observer != nullptr) {
            observer->subtreeInvalidated();
        }
    }
}

std::uint64_t Node::contentEpoch() const noexcept
{
    return content_epoch_;
}

std::optional<Aabbd> Node::subtreeBounds() const
{
    // The leaf types (Geometry) override this with their own frame's box. What is left here
    // is the container's union and the plain node's empty answer; any other class is unknown and the walk
    // falls back to its world-space boundingBox().
    if (const auto* group = obj_cast<Group>(this)) {
        if (cached_known_ && cached_stamp_ == bounds_stamp_) {
            return cached_bounds_;
        }
        ++cache_stats_.bounds_recomputes;
        Aabbd subtree = Aabbd::empty();
        for (const auto& child : group->children()) {
            const std::optional<Aabbd> child_box = child->subtreeBounds();
            if (!child_box.has_value()) {
                // Some node below answers only in world space (a custom leaf): this frame's box is UNKNOWN.
                // The cache stays invalid (no stamp is stored) so every collect takes the from-scratch path -
                // correct, and the documented price of a node the engine cannot see inside.
                cached_known_ = false;
                return std::nullopt;
            }
            subtree.expandBy(child_box->transformed(child->localTransformMatrix()));
        }
        cached_bounds_ = subtree;
        cached_stamp_  = bounds_stamp_;
        cached_known_  = true;
        return cached_bounds_;
    }
    // An exact plain Node has no content and no children: it answers empty. Any OTHER class answers
    // through its own boundingBox() only, which lives in world space and cannot be expressed in this
    // frame - unknown, so the walk falls back (and stays sound for any subclass).
    if (typeid(*this) == typeid(Node)) {
        return Aabbd::empty();
    }
    return std::nullopt;
}

std::uint32_t Node::subtreeLayerUnion(std::uint32_t inherited_layers) const
{
    const std::uint64_t epoch = detail::layerEpoch();
    if (cached_layer_known_ && cached_layer_epoch_ == epoch && cached_inherited_layers_ == inherited_layers) {
        return cached_subtree_layers_;
    }

    ++cache_stats_.layer_union_recomputes;
    const std::uint32_t layers       = layers_.value_or(inherited_layers);
    std::uint32_t       union_layers = layers;
    if (const auto* group = obj_cast<Group>(this)) {
        for (const auto& child : group->children()) {
            union_layers |= child->subtreeLayerUnion(layers);
        }
    }
    cached_subtree_layers_   = union_layers;
    cached_inherited_layers_ = inherited_layers;
    cached_layer_epoch_      = epoch;
    cached_layer_known_      = true;
    return union_layers;
}

NodeCacheStats Node::cacheStats() const noexcept
{
    return cache_stats_;
}

Node::Node()
  : id_(ContentRegistry::instance().allocate<NodeTag>())
{}

Node::~Node()
{
    // The id leaves with the object: a row, a snapshot or a backend table that still names it afterwards reads
    // "gone" instead of resolving to whatever the slot holds next (see ContentId.hpp).
    ContentRegistry::instance().release(id_.handle());
}

NodeId Node::id() const noexcept
{
    return id_;
}

String Node::name() const
{
    return name_;
}

void Node::setName(const String& name)
{
    name_ = name;
}

bool Node::isVisible() const
{
    return visible_;
}

void Node::setVisible(bool visible)
{
    if (visible_ == visible) {
        return; // re-stating the same flag is not an edit: keep the memo and publication stable
    }
    const bool was_visible = visible_;
    visible_                = visible;
    bool ancestors_visible  = true;
    for (const Node* node = parent_; node != nullptr; node = node->parent_) {
        if (!node->visible_) {
            ancestors_visible = false;
            break;
        }
    }
    Node* root = this;
    for (Node* node = this; node != nullptr; node = node->parent_) {
        root = node;
        ++node->content_epoch_;
    }
    // A visibility flip changes published rows whenever the chain was visible on either side of it; a toggle
    // wholly inside a hidden subtree states nothing the publication can draw.
    root->notifyChangeObservers(id_, ancestors_visible && (was_visible || visible_));
}

std::optional<std::uint32_t> Node::layers() const
{
    return layers_;
}

void Node::setLayers(std::uint32_t layers)
{
    if (layers_.has_value() && *layers_ == layers) {
        return; // same declaration: resolved layers below are unchanged
    }
    layers_ = layers;
    detail::announceLayerChange();
    announceContentChange();
}

void Node::clearLayers()
{
    if (!layers_.has_value()) {
        return; // already inheriting: nothing to withdraw
    }
    layers_.reset();
    detail::announceLayerChange();
    announceContentChange();
}

std::optional<int> Node::drawOrder() const
{
    return draw_order_;
}

void Node::setDrawOrder(int order)
{
    if (draw_order_.has_value() && *draw_order_ == order) {
        return;
    }
    draw_order_ = order;
    announceContentChange();
}

void Node::clearDrawOrder()
{
    if (!draw_order_.has_value()) {
        return;
    }
    draw_order_.reset();
    announceContentChange();
}

float Node::opacity() const
{
    return opacity_;
}

void Node::setOpacity(float opacity)
{
    // CLAMPED WHERE IT IS AUTHORED: opacity is a fraction of a surface, so a value outside [0, 1] is not a stronger
    // statement - and two NEGATIVE multipliers down one fold used to come back out positive, which made the picture
    // depend on how many nodes somebody happened to fade. Clamping here also makes the fold's clamp
    // a no-op instead of the only guard.
    const float clamped = std::clamp(opacity, 0.0f, 1.0f);
    if (opacity_ == clamped) {
        return;
    }
    opacity_ = clamped;
    announceContentChange();
}

rptr<Node> Node::parent() const
{
    return parent_;
}

Aabbd Node::boundingBox() const
{
    // Base Node is neither a container nor a leaf renderable, so it has no
    // extent of its own; concrete kinds (Group/Geometry) override this.
    return Aabbd::empty();
}

Mat4d Node::worldMatrix() const
{
    // Fold the local matrices from the top of the chain down to this node.
    // Non-transform nodes contribute the identity, so only enclosing
    // transform nodes (and this node itself when it is one) affect the
    // result.
    //
    // Walked bottom-up with a left-multiply per level: the previous recursive
    // form recomputed the whole ancestor chain at every level, i.e. O(depth^2)
    // matrix products for a chain of depth d, on a call every leaf makes once
    // per pass. This is O(depth) and produces the identical matrix.
    Mat4d       world = localTransformMatrix();
    const Node* p     = parent_;
    while (p != nullptr) {
        world = p->localTransformMatrix() * world;
        p     = p->parent_;
    }
    return world;
}

Mat4d Node::localTransformMatrix() const
{
    return Mat4d();
}

sptr<const ViewPlacement> Node::viewPlacement() const
{
    return {}; // placed by localTransformMatrix(): the common case (see the declaration)
}

VN_GRAPHICS_NS_END
