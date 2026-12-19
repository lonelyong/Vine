#include <vine/robotics/workcell/SceneObject.hpp>

#include <vine/robotics/workcell/Workcell.hpp>

VN_ROBOTICS_WORKCELL_NS_BEGIN

VN_OBJECT_META_IMPL(SceneObject, FramedObject, vn::INameable)

rptr<SceneObject> SceneObject::parentObject() const
{
    if (!workcell_) {
        return nullptr;
    }
    const auto parent_frame = owned_base_frame_->parent();
    if (!parent_frame) {
        return nullptr;
    }
    return workcell_->findObject(parent_frame);
}

std::vector<rptr<SceneObject>> SceneObject::childObjects() const
{
    std::vector<rptr<SceneObject>> children;
    if (!workcell_) {
        return children;
    }
    for (const auto object : workcell_->objects()) {
        if (object != this && object->parentObject() == this) {
            children.push_back(object);
        }
    }
    return children;
}

bool SceneObject::isChildOf(rptr<const SceneObject> parent) const
{
    return parent && parentObject() == parent;
}

bool SceneObject::isDescendantOf(rptr<const SceneObject> ancestor) const
{
    return ancestor && ancestor->baseFrame()->isAncestorOf(owned_base_frame_.get());
}

VN_ROBOTICS_WORKCELL_NS_END
