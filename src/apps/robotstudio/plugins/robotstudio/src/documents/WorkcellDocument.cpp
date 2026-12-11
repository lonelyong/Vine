#include "WorkcellDocument.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/logging/Log.hpp>
#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/Load.hpp>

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

kit::EditResult WorkcellDocument::reload()
{
    if (!source().valid()) {
        return { false, false, vn::String(u8"the document has no source to reload from") };
    }
    robotstudio::kit::WorkcellReadResult read = robotstudio::kit::readWorkcellFile(vn::appfw::fileSourcePath(source()));
    if (read.workcell == nullptr) {
        return { false, false, std::move(read.reason) };
    }
    adoptSourceWorkcell(std::shared_ptr<vn::robotics::workcell::Workcell>(std::move(read.workcell)));
    return { true, true, {} };
}

SceneSource WorkcellDocument::sceneSource() const
{
    SceneSource source;
    if (workcell_ != nullptr) {
        source.root = workcell_->worldFrame();
        const std::vector<vn::raw_ptr<vn::robotics::workcell::SceneObject>> objects = workcell_->objects();
        source.objects.reserve(objects.size());
        for (const vn::raw_ptr<vn::robotics::workcell::SceneObject> object : objects) {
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
        for (const vn::raw_ptr<vn::robotics::workcell::SceneObject> object : workcell_->objects()) {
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
                                               const vn::intrusive_ptr<vn::models::Shape>& shape,
                                               const kit::GeometryPlacement& placement)
{
    return applyContentEdit([this, &owner, &shape, &placement](vn::robotics::workcell::Workcell& cell) {
        return kit::addObjectCollision(cell, owner, shape, placement);
    });
}

kit::EditResult WorkcellDocument::addVisual(const vn::String& owner, const vn::intrusive_ptr<vn::models::Shape>& shape,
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
                                              const vn::intrusive_ptr<vn::models::Shape>& shape,
                                              const kit::GeometryPlacement& placement)
{
    return applyContentEdit([this, &owner, collision_index, &shape, &placement](vn::robotics::workcell::Workcell& cell) {
        return kit::setObjectCollision(cell, owner, collision_index, shape, placement);
    });
}

kit::EditResult WorkcellDocument::setVisual(const vn::String& owner, std::size_t visual_index,
                                            const vn::intrusive_ptr<vn::models::Shape>& shape,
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

bool WorkcellDocument::writeSource(const std::filesystem::path& path)
{
    if (workcell_ == nullptr) {
        return false;
    }
    const robotstudio::kit::SaveResult result = robotstudio::kit::saveWorkcellFile(*workcell_, path);
    if (!result.ok) {
        VN_LOGW("robotstudio: saving the workcell failed: {}", result.reason.as_std_str());
        return false;
    }
    return true;
}

std::vector<vn::String> WorkcellDocument::saveFormat() const
{
    return robotstudio::kit::workcellSaveExtensions();
}

} // namespace robotstudio
