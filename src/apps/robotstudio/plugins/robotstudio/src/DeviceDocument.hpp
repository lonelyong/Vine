#pragma once

#include <memory>
#include <utility>

#include <vine/String.hpp>
#include <vine/logging/Log.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/raw_ptr.hpp>
#include <robotstudio/kit/Load.hpp>

#include "RobotDocument.hpp"
#include "RobotDocumentSupport.hpp"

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
     * @brief A device document closes freely: there is no save prompt and no definition editor yet.
     *
     * @return true.
     */
    bool canClose() const override
    {
        return true;
    }

    /**
     * @brief Writes the definition back through the recorded source.
     *
     * @return true when the package was written; false when there is no source or the write failed.
     */
    bool save() override
    {
        if (device_ == nullptr || !source().valid()) {
            return false;
        }
        const robotstudio::kit::SaveResult result = robotstudio::kit::saveDeviceFile(*device_, pathOf(source()));
        if (!result.ok) {
            VN_LOGW("robotstudio: saving the device failed: {}", result.reason.as_std_str());
            return false;
        }
        markClean();
        return true;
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
