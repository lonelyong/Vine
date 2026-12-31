#include <vine/graphics/Group.hpp>

#include <algorithm>

#include "LayerEpoch.hpp"

VN_GRAPHICS_NS_BEGIN

VN_OBJECT_META_IMPL(Group, Node);

Group::Group() = default;

Group::~Group()
{
    bool detached_child = false;
    for (const sptr<Node>& child : children_) {
        if (child != nullptr && child->parent_ == this) {
            child->parent_ = nullptr;
            detached_child = true;
        }
    }
    if (detached_child) {
        detail::announceLayerChange();
    }
}

void Group::addChild(sptr<Node> child)
{
    if (child == nullptr) {
        return;
    }
    // Reject a re-parent that would close a cycle: if @p child is this node or
    // any of its ancestors, adopting it would make the graph non-tree, and
    // every tree traversal (command collection, bounds, picking, findNode)
    // recurses forever on it — a stack overflow rather than a visible error.
    // The graph is also the invariant the per-traversal bounds cache relies on
    // (a node has exactly one world matrix within one traversal).
    for (const Node* ancestor = this; ancestor != nullptr; ancestor = ancestor->parent_) {
        if (ancestor == child.get()) {
            return;
        }
    }
    // Detach from an existing parent (only Groups own children) before
    // re-parenting.
    if (child->parent_ != nullptr) {
        if (auto* old_parent = obj_cast<Group>(child->parent_)) {
            old_parent->removeChild(child.get());
        }
    }
    child->parent_ = this;
    children_.emplace_back(std::move(child));
    // The structure changed: the union this node answers with is stale, and so is every ancestor's
    // (see Node::announceContentChange).
    detail::announceLayerChange();
    announceContentChange();
}

void Group::removeChild(rptr<Node> child)
{
    if (child == nullptr) {
        return;
    }
    auto it = std::find_if(children_.begin(), children_.end(), [child](const sptr<Node>& ptr) { return ptr.get() == child; });
    if (it != children_.end()) {
        child->parent_ = nullptr;
        children_.erase(it);
        // The structure changed: the union this node answers with is stale (see Node::announceContentChange).
        detail::announceLayerChange();
        announceContentChange();
    }
}

const std::vector<sptr<Node>>& Group::children() const noexcept
{
    return children_;
}

Aabbd Group::boundingBox() const
{
    Aabbd box = Aabbd::empty();
    for (const auto& child : children_) {
        const Aabbd child_box = child->boundingBox();
        if (child_box.isValid()) {
            box.expandBy(child_box);
        }
    }
    return box;
}

VN_GRAPHICS_NS_END
