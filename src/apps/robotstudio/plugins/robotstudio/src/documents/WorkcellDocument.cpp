#include "WorkcellDocument.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/logging/Log.hpp>
#include <vine/Ptr.hpp>
#include <vine/appfw/DocumentFileFlow.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/Load.hpp>

#include "DocumentPayloads.hpp"

namespace robotstudio
{

WorkcellDocument::WorkcellDocument(vn::String name, vn::appfw::DocumentSource source,
                                   std::shared_ptr<vn::robotics::workcell::Workcell> workcell)
  : RoboticsDocument(std::move(name), std::move(source), kTypeId)
  , workcell_(std::move(workcell))
{
    if (workcell_ != nullptr) {
        state_.setup(workcell_->worldFrame());
    }
}

kit::EditResult WorkcellDocument::reload(vn::appfw::DocumentManager& documents)
{
    const vn::appfw::DocumentSource source = this->source();
    if (!vn::appfw::isFileSource(source)) {
        return { false, false, source.valid() ? vn::String(u8"the document's source cannot be read")
                                              : vn::String(u8"the document has no source to reload from") };
    }
    const std::optional<vn::appfw::DocumentFormatReader> reader =
      vn::appfw::DocumentFileFlow::readerForOpen(documents, source, typeId(), format());
    if (!reader.has_value()) {
        return { false, false, vn::String(u8"the document has no readable format to reload from") };
    }
    const vn::appfw::DocumentReadPreparation prepared = documents.prepareReadParameters(*reader);
    if (!prepared.problem.empty()) {
        return { false, false, prepared.problem };
    }
    const vn::appfw::DocumentReadResolution resolution = documents.resolveReadValues(prepared, {});
    if (!resolution.problem.empty()) {
        return { false, false, resolution.problem };
    }
    std::unique_ptr<vn::Object> payload = reader->read(source, resolution.values, {});
    const auto*                 loaded  = payload != nullptr ? vn::obj_cast<LoadedWorkcellPayload>(payload.get()) : nullptr;
    if (loaded == nullptr || loaded->workcell == nullptr) {
        return { false, false, vn::String(u8"the workcell could not be read") };
    }
    adoptSourceWorkcell(loaded->workcell);
    return { true, true, {} };
}

SceneSource WorkcellDocument::sceneSource() const
{
    SceneSource source;
    if (workcell_ != nullptr) {
        source.root = workcell_->worldFrame();
        const std::vector<vn::rptr<vn::robotics::workcell::SceneObject>> objects = workcell_->objects();
        source.objects.reserve(objects.size());
        for (const vn::rptr<vn::robotics::workcell::SceneObject> object : objects) {
            source.objects.push_back(object);
        }
    }
    source.state = &state_;
    return source;
}

kit::EditResult WorkcellDocument::applyJointValues(const vn::robotics::workcell::MotionDevice& device,
                                                   const vn::robotics::kinematics::Q& q, JointWrite write)
{
    if (workcell_ != nullptr) {
        for (const vn::rptr<vn::robotics::workcell::SceneObject> object : workcell_->objects()) {
            if (object != &device) {
                continue;
            }
            auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(object);
            if (motion == nullptr) {
                break;
            }
            kit::EditResult result = kit::applyQ(*motion, q, state_);
            if (!result.ok) {
                return result;
            }
            if (write == JointWrite::Commit) {
                // The gesture's result is the content: a preview has already moved the state to it, so `changed` only
                // says this call did not move it again. A gesture that changed nothing records nothing (2.30).
                const bool gesture_changed = result.changed || preview_pending_;
                preview_pending_            = false;
                if (gesture_changed) {
                    commitChange();
                }
            }
            else if (result.changed) {
                // The drag's live answer: the picture follows the hand, the document stays as it is.
                preview_pending_ = true;
                poseChanged.trigger(*this);
            }
            return result;
        }
    }
    return { false, false, vn::String(u8"the device is not part of this workcell") };
}

kit::EditResult WorkcellDocument::setObjectPose(const vn::String& owner, const kit::ObjectPose& pose)
{
    return applyContentEdit(
      [this, &owner, &pose](vn::robotics::workcell::Workcell& cell) { return kit::setObjectPose(cell, owner, pose, state_); });
}

kit::EditResult WorkcellDocument::addCollision(const vn::String& owner,
                                               const vn::sptr<vn::models::Shape>& shape,
                                               const kit::GeometryPlacement& placement)
{
    return applyContentEdit([this, &owner, &shape, &placement](vn::robotics::workcell::Workcell& cell) {
        return kit::addObjectCollision(cell, owner, shape, placement);
    });
}

kit::EditResult WorkcellDocument::addVisual(const vn::String& owner, const vn::sptr<vn::models::Shape>& shape,
                                            const kit::GeometryPlacement& placement)
{
    return applyContentEdit([this, &owner, &shape, &placement](vn::robotics::workcell::Workcell& cell) {
        return kit::addObjectVisual(cell, owner, shape, placement);
    });
}

kit::EditResult WorkcellDocument::removeCollision(const vn::String& owner, std::size_t collision_index)
{
    return applyContentEdit([this, &owner, collision_index](vn::robotics::workcell::Workcell& cell) {
        return kit::removeObjectCollision(cell, owner, collision_index);
    });
}

kit::EditResult WorkcellDocument::removeVisual(const vn::String& owner, std::size_t visual_index)
{
    return applyContentEdit([this, &owner, visual_index](vn::robotics::workcell::Workcell& cell) {
        return kit::removeObjectVisual(cell, owner, visual_index);
    });
}

kit::EditResult WorkcellDocument::setCollision(const vn::String& owner, std::size_t collision_index,
                                              const vn::sptr<vn::models::Shape>& shape,
                                              const kit::GeometryPlacement& placement)
{
    return applyContentEdit([this, &owner, collision_index, &shape, &placement](vn::robotics::workcell::Workcell& cell) {
        return kit::setObjectCollision(cell, owner, collision_index, shape, placement);
    });
}

kit::EditResult WorkcellDocument::setVisual(const vn::String& owner, std::size_t visual_index,
                                            const vn::sptr<vn::models::Shape>& shape,
                                            const kit::GeometryPlacement& placement)
{
    return applyContentEdit([this, &owner, visual_index, &shape, &placement](vn::robotics::workcell::Workcell& cell) {
        return kit::setObjectVisual(cell, owner, visual_index, shape, placement);
    });
}

void WorkcellDocument::adoptSourceWorkcell(std::shared_ptr<vn::robotics::workcell::Workcell> workcell)
{
    workcell_        = std::move(workcell);
    preview_pending_ = false; // a gesture cannot span the content it was posing
    state_           = {};
    if (workcell_ != nullptr) {
        state_.setup(workcell_->worldFrame());
    }
    adoptContent();
}

} // namespace robotstudio
