#include <vine/robotics/workcell/Workcell.hpp>

#include <algorithm>
#include <queue>

VN_ROBOTICS_WORKCELL_NS_BEGIN

Workcell::Workcell()
  : world_frame_(std::make_unique<kinematics::Frame>())
{
    world_frame_->setName(u8"world");
}

Workcell::~Workcell()
{
    // Release every object's ownership link to this workcell.
    for (auto& object : objects_) {
        object->workcell_ = nullptr;
    }
}

raw_ptr<SceneObject> Workcell::addObject(std::unique_ptr<SceneObject> object, raw_ptr<kinematics::Frame> parent_frame)
{
    if (!object) {
        return nullptr;
    }
    // Already held by another workcell.
    if (object->workcell_) {
        return nullptr;
    }
    // Names are unique; an empty name is allowed.
    if (!object->name().empty() && findObject(object->name())) {
        return nullptr;
    }

    const auto attach = parent_frame ? parent_frame : world_frame_.get();
    if (!isMountableOn(object.get(), attach)) {
        return nullptr;
    }

    const auto result = object.get();
    object->workcell_ = this;
    attach->addChild(object->baseFrame());
    objects_.push_back(std::move(object));
    return result;
}

bool Workcell::removeObject(const String& name)
{
    const auto it = std::find_if(objects_.begin(), objects_.end(), [&name](const auto& object) { return object->name() == name; });
    if (it == objects_.end()) {
        return false;
    }

    const auto removed = it->get();

    // Re-parent the objects mounted in removed's subtree onto removed's parent frame (or world).
    const auto reparent_frame = removed->baseFrame()->parent() ? removed->baseFrame()->parent() : world_frame_.get();
    for (const auto& object : objects_) {
        if (object.get() == removed) {
            continue;
        }
        if (removed->baseFrame()->isAncestorOf(object->baseFrame())) {
            const auto old_parent = object->baseFrame()->parent();
            if (old_parent) {
                old_parent->removeChild(object->baseFrame());
            }
            reparent_frame->addChild(object->baseFrame());
        }
    }

    removed->workcell_ = nullptr;
    if (auto* const old_parent = removed->baseFrame()->parent()) {
        old_parent->removeChild(removed->baseFrame());
    }
    objects_.erase(it);
    return true;
}

raw_ptr<SceneObject> Workcell::findObject(const String& name) const
{
    const auto it = std::find_if(objects_.begin(), objects_.end(), [&name](const auto& object) { return object->name() == name; });
    return it == objects_.end() ? nullptr : it->get();
}

raw_ptr<SceneObject> Workcell::findObject(raw_ptr<const kinematics::Frame> frame) const
{
    if (!frame) {
        return nullptr;
    }
    for (const auto& object : objects_) {
        const auto& frames = object->frames();
        if (std::find(frames.begin(), frames.end(), frame) != frames.end()) {
            return object.get();
        }
    }
    return nullptr;
}

std::vector<raw_ptr<SceneObject>> Workcell::objects() const
{
    std::vector<raw_ptr<SceneObject>> result;
    result.reserve(objects_.size());
    for (const auto& object : objects_) {
        result.push_back(object.get());
    }
    return result;
}

std::vector<raw_ptr<SceneObject>> Workcell::descendantsOf(raw_ptr<const SceneObject> object) const
{
    std::vector<raw_ptr<SceneObject>> descendants;
    if (!object) {
        return descendants;
    }
    for (const auto& candidate : objects_) {
        if (candidate.get() != object && candidate->isDescendantOf(object)) {
            descendants.push_back(candidate.get());
        }
    }
    return descendants;
}

std::vector<raw_ptr<kinematics::Frame>> Workcell::allFrames() const
{
    std::vector<raw_ptr<kinematics::Frame>> frames;
    std::queue<raw_ptr<kinematics::Frame>>  queue;
    queue.push(world_frame_.get());

    while (!queue.empty()) {
        const auto frame = queue.front();
        queue.pop();
        frames.push_back(frame);

        for (std::size_t i = 0; i < frame->childCount(); ++i) {
            queue.push(frame->childAt(i));
        }
    }
    return frames;
}

bool Workcell::changeObjectParent(raw_ptr<SceneObject> object, raw_ptr<kinematics::Frame> new_parent_frame)
{
    if (!object || !new_parent_frame) {
        return false;
    }
    if (object->workcell_ != this) {
        return false;
    }
    // The new parent frame must belong to this workcell (or be world) and must not form a cycle.
    if (!isMountableOn(object, new_parent_frame)) {
        return false;
    }
    // Parent unchanged.
    if (new_parent_frame == object->baseFrame()->parent()) {
        return true;
    }

    const auto old_parent = object->baseFrame()->parent();
    if (old_parent) {
        old_parent->removeChild(object->baseFrame());
    }
    new_parent_frame->addChild(object->baseFrame());
    return true;
}

bool Workcell::isMountableOn(raw_ptr<const SceneObject> object, raw_ptr<const kinematics::Frame> frame) const
{
    // The parent frame must be world or a frame of an object in this workcell; a foreign frame would mount the object
    // on a tree this workcell cannot see and leave a dangling parent() pointer.
    if (!frame || (frame != world_frame_.get() && !findObject(frame))) {
        return false;
    }
    // Refuse a frame cycle: the target must be neither the object's own frame nor one inside its subtree.
    return frame != object->baseFrame() && !object->baseFrame()->isAncestorOf(frame);
}

bool Workcell::changeObjectName(raw_ptr<SceneObject> object, const String& new_name)
{
    if (!object || object->workcell_ != this) {
        return false;
    }
    if (new_name.empty()) {
        return false;
    }
    if (const auto existing = findObject(new_name); existing && existing != object) {
        return false;
    }
    object->setName(new_name);
    return true;
}

VN_ROBOTICS_WORKCELL_NS_END
