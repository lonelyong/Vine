#include "DeviceDocument.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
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
#include <vine/robotics/kinematics/QState.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>
#include <robotstudio/kit/Load.hpp>

#include "DocumentPayloads.hpp"

namespace robotstudio
{

DeviceDocument::DeviceDocument(vn::String name, vn::appfw::DocumentSource source,
                               std::shared_ptr<vn::robotics::workcell::Device> device)
  : RoboticsDocument(std::move(name), std::move(source), kTypeId)
  , device_(std::move(device))
{
    if (device_ != nullptr) {
        state_.setup(device_->baseFrame());
    }
}

kit::EditResult DeviceDocument::reload(vn::appfw::DocumentManager& documents)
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
    const auto*                 loaded  = payload != nullptr ? vn::obj_cast<LoadedDevicePayload>(payload.get()) : nullptr;
    if (loaded == nullptr || loaded->device == nullptr) {
        return { false, false, vn::String(u8"the device could not be read") };
    }
    adoptSourceDevice(loaded->device);
    return { true, true, {} };
}

SceneSource DeviceDocument::sceneSource() const
{
    SceneSource source;
    if (device_ != nullptr) {
        source.root = device_->baseFrame();
        source.objects.push_back(device_.get());
    }
    source.state = &state_;
    return source;
}

kit::EditResult DeviceDocument::applyJointValues(const vn::robotics::workcell::MotionDevice& device,
                                                 const vn::robotics::kinematics::Q& q, JointWrite write)
{
    // A device has no content a pose could change, so a drag and a release are the same answer for this format.
    static_cast<void>(write);

    auto* motion = device_ != nullptr ? dynamic_cast<vn::robotics::workcell::MotionDevice*>(device_.get()) : nullptr;
    if (motion == nullptr || motion != &device) {
        return { false, false, vn::String(u8"the device is not this document's device") };
    }
    kit::EditResult result = kit::applyQ(*motion, q, state_);
    if (result.ok && result.changed) {
        poseChanged.trigger(*this);
    }
    return result;
}

kit::EditResult DeviceDocument::addCollision(const vn::String& owner, const vn::sptr<vn::models::Shape>& shape,
                                            const kit::GeometryPlacement& placement)
{
    return applyDefinitionEdit([&](const vn::robotics::workcell::Device& definition) {
        return kit::addLinkCollision(definition, owner, shape, placement);
    });
}

kit::EditResult DeviceDocument::addVisual(const vn::String& owner, const vn::sptr<vn::models::Shape>& shape,
                                          const kit::GeometryPlacement& placement)
{
    return applyDefinitionEdit([&](const vn::robotics::workcell::Device& definition) {
        return kit::addLinkVisual(definition, owner, shape, placement);
    });
}

kit::EditResult DeviceDocument::removeCollision(const vn::String& owner, std::size_t collision_index)
{
    return applyDefinitionEdit([&](const vn::robotics::workcell::Device& definition) {
        return kit::removeLinkCollision(definition, owner, collision_index);
    });
}

kit::EditResult DeviceDocument::removeVisual(const vn::String& owner, std::size_t visual_index)
{
    return applyDefinitionEdit([&](const vn::robotics::workcell::Device& definition) {
        return kit::removeLinkVisual(definition, owner, visual_index);
    });
}

kit::EditResult DeviceDocument::setCollision(const vn::String& owner, std::size_t collision_index,
                                            const vn::sptr<vn::models::Shape>& shape,
                                            const kit::GeometryPlacement& placement)
{
    return applyDefinitionEdit([&](const vn::robotics::workcell::Device& definition) {
        return kit::setLinkCollision(definition, owner, collision_index, shape, placement);
    });
}

kit::EditResult DeviceDocument::setVisual(const vn::String& owner, std::size_t visual_index,
                                          const vn::sptr<vn::models::Shape>& shape,
                                          const kit::GeometryPlacement& placement)
{
    return applyDefinitionEdit([&](const vn::robotics::workcell::Device& definition) {
        return kit::setLinkVisual(definition, owner, visual_index, shape, placement);
    });
}

kit::EditResult DeviceDocument::setMetadata(const vn::robotics::workcell::DeviceMetadata& metadata)
{
    return applyDefinitionEdit(
      [&](const vn::robotics::workcell::Device& definition) { return kit::setMetadata(definition, metadata); });
}

kit::EditResult DeviceDocument::setAdditionalParameters(
  const vn::robotics::workcell::DeviceData::AdditionalParameters& parameters)
{
    return applyDefinitionEdit([&](const vn::robotics::workcell::Device& definition) {
        return kit::setAdditionalParameters(definition, parameters);
    });
}

kit::EditResult DeviceDocument::setLinkRole(const vn::String& link_name, kit::LinkRole role)
{
    return applyDefinitionEdit([&](const vn::robotics::workcell::Device& definition) {
        return kit::setLinkRole(definition, link_name, role);
    });
}

kit::EditResult DeviceDocument::setPinhole(const vn::String& link_name, const kit::PinholeSpec& spec)
{
    return applyDefinitionEdit([&](const vn::robotics::workcell::Device& definition) {
        return kit::setPinhole(definition, link_name, spec);
    });
}

kit::EditResult
DeviceDocument::setMeasurementParameters(const vn::robotics::workcell::Scanner::MeasurementParameters& parameters)
{
    return applyDefinitionEdit([&](const vn::robotics::workcell::Device& definition) {
        return kit::setMeasurementParameters(definition, parameters);
    });
}

kit::EditResult DeviceDocument::installDefinition(std::unique_ptr<vn::robotics::workcell::DeviceData> definition)
{
    if (device_ == nullptr || definition == nullptr) {
        return { false, false, vn::String(u8"the document has no device definition to replace") };
    }

    // The old joint frames die in init(), so the pose is captured by NAME before the replacement.
    std::vector<std::pair<vn::String, vn::robotics::kinematics::Q>> old_values;
    old_values.reserve(device_->joints().size());
    for (const vn::rptr<vn::robotics::workcell::Joint> joint : device_->joints()) {
        if (joint != nullptr && !joint->dofInfos().empty()) {
            old_values.emplace_back(joint->name(), state_.qstate(joint).getQ(joint));
        }
    }

    try {
        device_->init(std::move(definition));
    }
    catch (const std::exception& e) {
        return { false, false, vn::String::fromUtf8(e.what()) };
    }
    state_ = {};
    state_.setup(device_->baseFrame());

    const auto* motion = dynamic_cast<const vn::robotics::workcell::MotionDevice*>(device_.get());
    vn::robotics::kinematics::Q q;
    std::size_t offset = 0;
    for (const vn::rptr<vn::robotics::workcell::Joint> joint : device_->joints()) {
        if (joint == nullptr) {
            continue;
        }
        const vn::robotics::kinematics::Q* old = nullptr;
        for (const auto& entry : old_values) {
            if (entry.first == joint->name() && entry.second.size() == joint->dofInfos().size()) {
                old = &entry.second;
                break;
            }
        }
        for (std::size_t dof = 0; dof < joint->dofInfos().size(); ++dof, ++offset) {
            double value = old != nullptr ? (*old)[dof] : 0.0;
            if (motion != nullptr && offset < motion->lowerBounds().size()) {
                const double lower = motion->lowerBounds()[offset];
                const double upper = motion->upperBounds()[offset];
                if (lower < upper) {
                    value = std::clamp(value, lower, upper);
                }
            }
            q.append(value);
        }
    }
    try {
        device_->setQ(q, state_);
    }
    catch (...) {
        // A state the new definition refuses (a narrowed limit, a changed dof count) is not the definition's
        // failure: the install succeeded, and the pose simply starts at zero.
        state_ = {};
        state_.setup(device_->baseFrame());
    }
    commitChange();
    return { true, true, {} };
}

void DeviceDocument::adoptSourceDevice(std::shared_ptr<vn::robotics::workcell::Device> device)
{
    device_ = std::move(device);
    state_  = {};
    if (device_ != nullptr) {
        state_.setup(device_->baseFrame());
    }
    adoptContent();
}

} // namespace robotstudio
