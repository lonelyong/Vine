#pragma once

#include <algorithm>
#include <exception>
#include <memory>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/logging/Log.hpp>
#include <vine/robotics/kinematics/QState.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/raw_ptr.hpp>
#include <robotstudio/kit/Load.hpp>

#include "RobotDocument.hpp"

namespace robotstudio
{

/**
 * @brief One device definition opened in this product.
 *
 * @details
 * - The document owns the device and the scene state that poses it; the state is set up on the device's base frame, so
 *   `Device::getQ(state)` / `setQ(q, state)` address one tree.
 * - Posing the device is VIEW state: a `.vdevpkg` stores the definition, not a joint configuration, so only a
 *   definition edit (a later capability) dirties this document.
 * - Saving writes the definition back through the source the opener recorded.
 */
class DeviceDocument final : public RobotDocument {
  public:
    /// The registered type id.
    static constexpr const char8_t* kTypeId = u8"device";

  public:
    /**
     * @brief Builds a device document.
     *
     * @param name   Display name.
     * @param source Where the definition came from; invalid for content with no file.
     * @param device The device; null is an empty document.
     */
    DeviceDocument(vn::String name, vn::appfw::DocumentSource source, std::shared_ptr<vn::robotics::workcell::Device> device)
      : name_(std::move(name))
      , device_(std::move(device))
    {
        if (device_ != nullptr) {
            state_.setup(device_->baseFrame());
        }
        setSource(std::move(source));
    }

  public:
    vn::String typeId() const override
    {
        return vn::String(kTypeId);
    }

    vn::String title() const override
    {
        return name_;
    }

    /**
     * @brief Writes the definition back through the recorded source.
     *
     * @return true when the package was written; false when there is no source or the write failed.
     */
    bool save() override
    {
        // One write path: writing to the recorded source is a save-as to the source it already has.
        return saveAs(source());
    }

    /**
     * @brief Writes the definition as a device package at `source`, and records it on success.
     *
     * @details
     * - The kit owns the format rule: a path that is not one of `kit::deviceSaveExtensions()` is refused with a
     *   sentence, so a save-as cannot produce a zip under a `.vdev` name (`2.7`).
     * - A failed write leaves the recorded source and the dirty flag alone, which is what lets the user answer the
     *   save-as question again.
     *
     * @param source The file to write; an invalid source is refused.
     * @return true when the package was written and recorded; false otherwise.
     */
    bool saveAs(const vn::appfw::DocumentSource& source) override
    {
        if (device_ == nullptr || !source.valid()) {
            return false;
        }
        const robotstudio::kit::SaveResult result = robotstudio::kit::saveDeviceFile(*device_, vn::appfw::fileSourcePath(source));
        if (!result.ok) {
            VN_LOGW("robotstudio: saving the device failed: {}", result.reason.as_std_str());
            return false;
        }
        setSource(source);
        markClean();
        return true;
    }

    /**
     * @brief The format a save of this definition writes: the device package, and not the read-only loose form.
     *
     * @return `kit::deviceSaveExtensions()` (`.vdevpkg`), so the picker and the writer agree.
     */
    std::vector<vn::String> saveExtensions() const override
    {
        return robotstudio::kit::deviceSaveExtensions();
    }

  public:
    /**
     * @brief Returns the device this document owns.
     *
     * @return The device; null for an empty document.
     */
    [[nodiscard]] vn::raw_ptr<vn::robotics::workcell::Device> device() const
    {
        return device_.get();
    }

    /**
     * @brief This document IS one definition, so the builder's surfaces may name its device (`2.17`).
     *
     * @return The device; null for an empty document.
     */
    [[nodiscard]] vn::raw_ptr<const vn::robotics::workcell::Device> definitionDevice() const override
    {
        return device_.get();
    }

    /**
     * @brief Returns the state that poses the device.
     *
     * @return The state.
     */
    [[nodiscard]] vn::robotics::kinematics::State& state()
    {
        return state_;
    }

    /// Returns the state that poses the device.
    [[nodiscard]] const vn::robotics::kinematics::State& state() const
    {
        return state_;
    }

    /**
     * @brief Answers the one-object scene this document shows.
     *
     * @details
     * - A device document is not a one-object workcell (2.2): the root is the device's own base frame, which is what
     *   makes the base-frame pose of the document identity and every link pose relative to it.
     *
     * @return The device as the single object, posed by this document's state; empty when the device is null.
     */
    [[nodiscard]] SceneSource sceneSource() const override
    {
        SceneSource source;
        if (device_ != nullptr) {
            source.root = device_->baseFrame();
            source.objects.push_back(device_.get());
        }
        source.state = &state_;
        return source;
    }

    /**
     * @brief Poses the device and announces a POSE change only: the definition is untouched (2.7).
     *
     * @details
     * - `.vdevpkg` stores the definition, not a joint configuration, so a pose is view state: it fires `poseChanged`
     *   and never `changed`, and the document stays clean.
     *
     * @param device The device to pose; must be this document's own device.
     * @param q      The joint values, one per degree of freedom.
     * @return Whether the state changed, and why not.
     */
    [[nodiscard]] kit::EditResult applyJointValues(const vn::robotics::workcell::MotionDevice& device,
                                                   const vn::robotics::kinematics::Q& q) override
    {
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

    /**
     * @brief Installs a new definition of this document's device, re-poses the state and announces one content change.
     *
     * @details
     * - A definition edit never mutates the live one: the kit builds a complete new `DeviceData` (a clone plus the
     *   edit), and this is the one place that hands it to `Device::init()` - which validates it, rebuilds the link and
     *   joint views and replaces the joint frames (`2.16`).
     * - The state was set up on the OLD joint frames, so it is set up again on the device's base frame (which survives
     *   the reconfiguration). The pose of every joint that still exists is carried across by NAME and clamped to its
     *   new limits, so renaming a link, changing a limit or moving a joint does not throw the picture back to zero;
     *   a joint the edit added starts at zero. That is the reference builder's "an edit survives a rebuild" rule.
     * - `init()` throws only for a definition its validation refuses; the kit has already checked the user-caused
     *   failures, so the catch is the last line of defence and answers the sentence instead of letting it escape a
     *   command (`N7`).
     *
     * @param definition The complete definition to install; null is refused and changes nothing.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult installDefinition(std::unique_ptr<vn::robotics::workcell::DeviceData> definition)
    {
        if (device_ == nullptr || definition == nullptr) {
            return { false, false, vn::String(u8"the document has no device definition to replace") };
        }

        // The old joint frames die in init(), so the pose is captured by NAME before the replacement.
        std::vector<std::pair<vn::String, vn::robotics::kinematics::Q>> old_values;
        old_values.reserve(device_->joints().size());
        for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : device_->joints()) {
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
        for (const vn::raw_ptr<vn::robotics::workcell::Joint> joint : device_->joints()) {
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

    /**
     * @brief Installs content that now equals its source (a reload): replaces the device, re-poses at its base frame and
     *        announces once with the document clean.
     *
     * @param device The device the source just produced; null is an empty document.
     */
    void adoptSourceDevice(std::shared_ptr<vn::robotics::workcell::Device> device)
    {
        device_ = std::move(device);
        state_  = {};
        if (device_ != nullptr) {
            state_.setup(device_->baseFrame());
        }
        adoptContent();
    }

  private:
    vn::String                                      name_;
    std::shared_ptr<vn::robotics::workcell::Device> device_;
    vn::robotics::kinematics::State                 state_;
};

} // namespace robotstudio
