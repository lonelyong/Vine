#pragma once

#include <memory>
#include <utility>

#include <vine/String.hpp>
#include <vine/logging/Log.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <vine/raw_ptr.hpp>
#include <robotstudio/kit/Load.hpp>

#include "RobotDocument.hpp"
#include "RobotDocumentSupport.hpp"

namespace robotstudio
{

/**
 * @brief One workcell opened in this product.
 *
 * @details
 * - The document owns the workcell and the scene state that poses it; the state is set up on the world frame, so every
 *   object's pose and every device's joint values come from one tree.
 * - A scene's joint values ARE document content: the package stores home and current q, so posing a device dirties the
 *   scene and the next save writes it.
 */
class SceneDocument final : public RobotDocument {
  public:
    /// The registered type id.
    static constexpr const char8_t* kTypeId = u8"scene";

  public:
    /**
     * @brief Builds a scene document.
     *
     * @param name     Display name.
     * @param source   Where the workcell came from; invalid for content with no file.
     * @param workcell The workcell; null is an empty document.
     */
    SceneDocument(vn::String name, vn::appfw::DocumentSource source, std::shared_ptr<vn::robotics::workcell::Workcell> workcell)
      : name_(std::move(name))
      , workcell_(std::move(workcell))
    {
        if (workcell_ != nullptr) {
            state_.setup(workcell_->worldFrame());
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
     * @brief A scene document closes freely: there is no save prompt yet.
     *
     * @return true.
     */
    bool canClose() const override
    {
        return true;
    }

    /**
     * @brief Writes the workcell back through the recorded source.
     *
     * @return true when the package was written; false when there is no source or the write failed.
     */
    bool save() override
    {
        if (workcell_ == nullptr || !source().valid()) {
            return false;
        }
        const robotstudio::kit::SaveResult result = robotstudio::kit::saveWorkcellFile(*workcell_, pathOf(source()));
        if (!result.ok) {
            VN_LOGW("robotstudio: saving the workcell failed: {}", result.reason.as_std_str());
            return false;
        }
        markClean();
        return true;
    }

  public:
    /**
     * @brief Returns the workcell this document owns.
     *
     * @return The workcell; null for an empty document.
     */
    [[nodiscard]] vn::raw_ptr<vn::robotics::workcell::Workcell> workcell() const
    {
        return workcell_.get();
    }

    /**
     * @brief Returns the state that poses the workcell.
     *
     * @return The state.
     */
    [[nodiscard]] vn::robotics::kinematics::State& state()
    {
        return state_;
    }

    /// Returns the state that poses the workcell.
    [[nodiscard]] const vn::robotics::kinematics::State& state() const
    {
        return state_;
    }

    /**
     * @brief Answers the scene this document shows: the world frame, every object, and the state that poses them.
     *
     * @details
     * - The object list is copied from the workcell each time it is asked for: the workcell owns the objects, and a
     *   stored copy would be a second truth that a removed object outlives (`G1`, `N5`).
     *
     * @return The source; its pointers stay valid while this document lives.
     */
    [[nodiscard]] SceneSource sceneSource() const override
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

    /**
     * @brief Poses one motion device and commits ONE content edit: the package stores joint values (2.7).
     *
     * @details
     * - A scene's `q` is content - home and current values are written to the package - so the write is one
     *   `commitChange()`: the document turns dirty and every subscriber re-reads, the view by rebuilding its scene.
     * - A device that is not part of this workcell is refused and changes nothing.
     *
     * @param device A motion device of this workcell.
     * @param q      The joint values, one per degree of freedom.
     * @return Whether the state changed, and why not.
     */
    [[nodiscard]] kit::EditResult applyJointValues(const vn::robotics::workcell::MotionDevice& device,
                                                   const vn::robotics::kinematics::Q& q) override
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
                if (result.ok && result.changed) {
                    commitChange();
                }
                return result;
            }
        }
        return { false, false, vn::String(u8"the device is not part of this workcell") };
    }

    /**
     * @brief Installs content that now equals its source (a reload).
     *
     * @param workcell The workcell the source just produced; null is an empty document.
     */
    void adoptSourceWorkcell(std::shared_ptr<vn::robotics::workcell::Workcell> workcell)
    {
        workcell_ = std::move(workcell);
        state_    = {};
        if (workcell_ != nullptr) {
            state_.setup(workcell_->worldFrame());
        }
        adoptContent();
    }

  private:
    vn::String                                         name_;
    std::shared_ptr<vn::robotics::workcell::Workcell> workcell_;
    vn::robotics::kinematics::State                    state_;
};

} // namespace robotstudio
