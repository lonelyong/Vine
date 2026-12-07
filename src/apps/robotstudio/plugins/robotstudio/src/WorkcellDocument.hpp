#pragma once

#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/logging/Log.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <vine/raw_ptr.hpp>
#include <robotstudio/kit/Load.hpp>

#include "RoboticsDocument.hpp"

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
class WorkcellDocument final : public RoboticsDocument {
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
    WorkcellDocument(vn::String name, vn::appfw::DocumentSource source, std::shared_ptr<vn::robotics::workcell::Workcell> workcell)
      : RoboticsDocument(std::move(name), std::move(source), kTypeId)
      , workcell_(std::move(workcell))
    {
        if (workcell_ != nullptr) {
            state_.setup(workcell_->worldFrame());
        }
    }

  public:
    /**
     * @brief Re-reads this workcell from its source through `kit::readWorkcellFile` and adopts it.
     *
     * @details
     * - RELOAD IS THE FORMAT'S RULE: the scene counterpart of `DeviceDocument::reload()`, and the reason the
     *   `reload_document` command never branches on a document type (`2.27`).
     * - A failed read answers the kit's sentence and leaves the content, the source and the dirty flag alone (`R4`).
     *
     * @return Whether the content was replaced, and why not.
     */
    [[nodiscard]] kit::EditResult reload() override
    {
        if (!source().valid()) {
            return { false, false, vn::String(u8"the document has no source to reload from") };
        }
        robotstudio::kit::WorkcellRead read = robotstudio::kit::readWorkcellFile(vn::appfw::fileSourcePath(source()));
        if (read.workcell == nullptr) {
            return { false, false, std::move(read.reason) };
        }
        adoptSourceWorkcell(std::shared_ptr<vn::robotics::workcell::Workcell>(std::move(read.workcell)));
        return { true, true, {} };
    }

  public:
    /**
     * @brief Returns the workcell this document owns.
     *
     * @return The workcell; null for an empty document.
     */
    [[nodiscard]] vn::raw_ptr<vn::robotics::workcell::Workcell> workcell() const override
    {
        return workcell_.get();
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
     * @brief Appends one collision body to a rigid object of this scene, committing one content change.
     *
     * @details
     * - The owner is a SCENE OBJECT name; a device is refused by the kit, because its link bodies belong to its
     *   definition (`2.33`). A body changes no frame, so this is a content edit - the state still fits the tree - and the
     *   commit is one (`2.19`).
     *
     * @param owner The rigid object that receives the body.
     * @param spec  The primitive and its placement in the object's base frame.
     * @return The kit's answer; a change commits once.
     */
    [[nodiscard]] kit::EditResult addCollision(const vn::String& owner, const kit::CollisionSpec& spec) override
    {
        return applyContentEdit([this, &owner, &spec](vn::robotics::workcell::Workcell& cell) {
            return kit::addObjectCollision(cell, owner, spec);
        });
    }

    /**
     * @brief Removes one collision body from a rigid object of this scene, committing one content change.
     *
     * @param owner           The rigid object that loses the body.
     * @param collision_index The body's index in the object's collision list.
     * @return The kit's answer; a change commits once.
     */
    [[nodiscard]] kit::EditResult removeCollision(const vn::String& owner, std::size_t collision_index) override
    {
        return applyContentEdit([this, &owner, collision_index](vn::robotics::workcell::Workcell& cell) {
            return kit::removeObjectCollision(cell, owner, collision_index);
        });
    }

    /**
     * @brief Applies one kit scene edit that does not change the frame tree, and commits one content change.
     *
     * @details
     * - A rename changes a name, not a joint, so the state still fits the tree and is left alone; a structure edit
     *   (which can add or remove joint frames) uses `applyStructureEdit` instead.
     * - The edit itself is the kit's; this class only decides what its result means for the document: a refusal or a
     *   no-op changes nothing, a change commits once.
     *
     * @param edit The kit call, invoked with this document's workcell; it mutates the workcell and answers what it did.
     * @return The kit's answer, unchanged.
     */
    template <typename Edit>
    [[nodiscard]] kit::EditResult applyContentEdit(Edit&& edit)
    {
        if (workcell_ == nullptr) {
            return { false, false, vn::String(u8"the document has no workcell") };
        }

        kit::EditResult result = edit(*workcell_);
        if (result.ok && result.changed) {
            commitChange();
        }
        return result;
    }

    /**
     * @brief Applies one structure edit to the workcell, keeps what a surviving device was posed at, and commits one
     *        content change.
     *
     * @details
     * - A structure edit (add, remove, mount) can add or remove joint frames, and the state is keyed by joint frame. It
     *   is rebuilt on the world frame after the workcell accepted the edit: a stale key would answer a later joint at a
     *   reused address with the removed joint's offset (`P10`).
     * - The rebuild zero-fills every joint, so every motion device that was in the scene before the edit gets its q back
     *   by NAME. The edit does not rename anything, and a name is the identity a removed and re-added object cannot
     *   share.
     * - The edit itself is the kit's; this class only decides what its result means for the document: a refusal or a
     *   no-op changes nothing, a change commits once.
     *
     * @param edit The kit call, invoked with this document's workcell; it mutates the workcell and answers what it did.
     * @return The kit's answer, unchanged.
     */
    template <typename Edit>
    [[nodiscard]] kit::EditResult applyStructureEdit(Edit&& edit)
    {
        if (workcell_ == nullptr) {
            return { false, false, vn::String(u8"the document has no workcell") };
        }

        struct PosedDevice {
            vn::String                  name;
            vn::robotics::kinematics::Q q;
        };
        std::vector<PosedDevice> posed;
        for (const vn::raw_ptr<vn::robotics::workcell::SceneObject> object : workcell_->objects()) {
            if (auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(object); motion != nullptr) {
                posed.push_back(PosedDevice{ .name = motion->name(), .q = motion->getQ(state_) });
            }
        }

        kit::EditResult result = edit(*workcell_);
        if (!result.ok || !result.changed) {
            return result;
        }

        state_ = {};
        state_.setup(workcell_->worldFrame());
        for (const PosedDevice& device : posed) {
            auto* motion = dynamic_cast<vn::robotics::workcell::MotionDevice*>(workcell_->findObject(device.name));
            if (motion == nullptr || motion->kinematics() == nullptr) {
                continue; // the object was removed, or it is not a poseable device
            }
            try {
                motion->setQ(device.q, state_);
            }
            catch (const std::exception&) {
                // The same definition answers the same size, so this cannot happen; a device left at zero is still
                // drawable, and failing the whole edit after the workcell changed would report the wrong thing.
            }
        }

        commitChange();
        return result;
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

  protected:
    bool writeSource(const std::filesystem::path& path) override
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

    std::vector<vn::String> saveFormat() const override
    {
        return robotstudio::kit::workcellSaveExtensions();
    }

  private:
    std::shared_ptr<vn::robotics::workcell::Workcell> workcell_;
};

} // namespace robotstudio
