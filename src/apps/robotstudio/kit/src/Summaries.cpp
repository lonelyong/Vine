#include <robotstudio/kit/Summaries.hpp>

#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>

namespace robotstudio::kit
{

DeviceSummary deviceSummary(const vn::robotics::workcell::Device& device)
{
    DeviceSummary summary;
    summary.name = device.name();
    summary.kind = device.deviceKind();
    summary.link_count = device.links().size();
    summary.joint_count = device.joints().size();

    if (const auto* motion = dynamic_cast<const vn::robotics::workcell::MotionDevice*>(&device); motion != nullptr) {
        if (const auto* kinematics = motion->kinematics(); kinematics != nullptr) {
            summary.dof = kinematics->dof();
        }
    }

    for (const auto& link : device.links()) {
        if (link == nullptr) {
            continue;
        }
        summary.visual_count += link->visuals().size();
        summary.collision_count += link->collisions().size();
    }
    return summary;
}

SceneSummary sceneSummary(const vn::robotics::workcell::Workcell& cell)
{
    SceneSummary summary;
    for (const auto& object : cell.objects()) {
        if (object == nullptr) {
            continue;
        }
        ++summary.object_count;
        if (object->kind() == vn::robotics::workcell::SceneObjectKind::Device) {
            ++summary.device_count;
        }
        else if (object->kind() == vn::robotics::workcell::SceneObjectKind::Coordinate) {
            ++summary.coordinate_count;
        }
        else {
            ++summary.rigid_count;
        }
    }
    summary.frame_count = cell.allFrames().size();
    return summary;
}

} // namespace robotstudio::kit
