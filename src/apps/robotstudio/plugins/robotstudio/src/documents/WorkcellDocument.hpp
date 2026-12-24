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
#include <vine/Ptr.hpp>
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
    WorkcellDocument(vn::String name, vn::appfw::DocumentSource source, std::shared_ptr<vn::robotics::workcell::Workcell> workcell);

  public:
    /**
     * @brief Re-reads this workcell from its source through its registered format's `read` and adopts it.
     *
     * @details
     * - RELOAD IS THE FORMAT'S RULE: the scene counterpart of `DeviceDocument::reload()`, and the reason the
     *   `reload_document` command never branches on a document type (`2.27`).
     * - The readable codec is resolved by the file flow (the document's recorded format first, else the type-scoped
     *   file suffix); the format's `read` answers the `LoadedWorkcellPayload` this document adopts.
     * - A failed read leaves the content, the source and the dirty flag alone (`R4`).
     *
     * @param documents The manager whose format registry resolves the readable codec; borrowed.
     * @return Whether the content was replaced, and why not.
     */
    [[nodiscard]] kit::EditResult reload(vn::appfw::DocumentManager& documents) override;

  public:
    /**
     * @brief Returns the workcell this document owns.
     *
     * @return The workcell; null for an empty document.
     */
    vn::rptr<vn::robotics::workcell::Workcell> workcell() const override
    {
        return workcell_.get();
    }

    /**
     * @brief Returns the shared owner of the workcell: what the type's content payload carries.
     *
     * @return The workcell the document owns; null for an empty document.
     */
    std::shared_ptr<vn::robotics::workcell::Workcell> sharedWorkcell() const
    {
        return workcell_;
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
    SceneSource sceneSource() const override;

    /**
     * @brief Poses one motion device: a `Commit` is ONE content edit (the package stores joint values), a `Preview` is none.
     *
     * @details
     * - A scene's `q` is content - home and current values are written to the package - so the end of a gesture is
     *   one `commitChange()`: the document turns dirty and every subscriber re-reads, the view by rebuilding its scene.
     * - A PREVIEW is the drag's live answer: the state moves and `poseChanged` fires, so the view re-poses the nodes it
     *   already built, the document stays clean and no scene graph is rebuilt per mouse move (`2.30`).
     * - A device that is not part of this workcell is refused and changes nothing.
     *
     * @param device A motion device of this workcell.
     * @param q      The joint values, one per degree of freedom.
     * @param write  Whether the hand is still moving (`Preview`) or the gesture ended (`Commit`).
     * @return Whether the state changed, and why not.
     */
    [[nodiscard]] kit::EditResult applyJointValues(const vn::robotics::workcell::MotionDevice& device,
                                                   const vn::robotics::kinematics::Q& q, JointWrite write) override;

    /**
     * @brief Places one scene object's base frame at a pose stated in a reference frame, committing one content change.
     *
     * @details
     * - A pose changes no frame, so the state still fits the tree and this is a content edit (`2.19`); the pose is
     *   content because the package writes every object's origin (`2.44`).
     * - The kit resolves the object by name and refuses an unknown name, a foreign reference frame and a pose the
     *   object already holds; this class only commits when the workcell changed.
     *
     * @param owner The scene object to place.
     * @param pose  The six numbers and the reference frame they are stated in.
     * @return The kit's answer; a change commits once.
     */
    [[nodiscard]] kit::EditResult setObjectPose(const vn::String& owner, const kit::ObjectPose& pose) override;

    /**
     * @brief Appends one collision geometry to a rigid object of this scene, committing one content change.
     *
     * @details
     * - The owner is a SCENE OBJECT name; a device is refused by the kit, because its link bodies belong to its
     *   definition (`2.33`). A body changes no frame, so this is a content edit - the state still fits the tree - and the
     *   commit is one (`2.19`).
     *
     * @param owner     The rigid object that receives the geometry.
     * @param shape     The built shape; null is refused.
     * @param placement Where it sits in the object's base frame.
     * @return The kit's answer; a change commits once.
     */
    [[nodiscard]] kit::EditResult addCollision(const vn::String& owner,
                                               const vn::sptr<vn::models::Shape>& shape,
                                               const kit::GeometryPlacement& placement) override;

    /**
     * @brief Appends one visual geometry to a rigid object of this scene, committing one content change.
     *
     * @param owner     The rigid object that receives the geometry.
     * @param shape     The built shape; null is refused.
     * @param placement Where it sits in the object's base frame.
     * @return The kit's answer; a change commits once.
     */
    [[nodiscard]] kit::EditResult addVisual(const vn::String& owner,
                                           const vn::sptr<vn::models::Shape>& shape,
                                           const kit::GeometryPlacement& placement) override;

    /**
     * @brief Removes one collision geometry from a rigid object of this scene, committing one content change.
     *
     * @param owner           The rigid object that loses the geometry.
     * @param collision_index The geometry's index in the object's collision list.
     * @return The kit's answer; a change commits once.
     */
    [[nodiscard]] kit::EditResult removeCollision(const vn::String& owner, std::size_t collision_index) override;

    /**
     * @brief Removes one visual geometry from a rigid object of this scene, committing one content change.
     *
     * @param owner        The rigid object that loses the geometry.
     * @param visual_index The geometry's index in the object's visual list.
     * @return The kit's answer; a change commits once.
     */
    [[nodiscard]] kit::EditResult removeVisual(const vn::String& owner, std::size_t visual_index) override;

    /**
     * @brief Replaces one collision geometry of a rigid object of this scene, committing one content change.
     *
     * @details
     * - The owner is a SCENE OBJECT name that must name a `RigidObject`; the geometry keeps its index in the object's
     *   list. A body changes no frame, so this is a content edit and the commit is one (`2.19`, `2.33`).
     *
     * @param owner           The rigid object whose body is edited.
     * @param collision_index The geometry's index in the object's collision list.
     * @param shape           The built shape; null is refused.
     * @param placement       The geometry's placement in the object's base frame.
     * @return The kit's answer; a change commits once.
     */
    [[nodiscard]] kit::EditResult setCollision(const vn::String& owner, std::size_t collision_index,
                                               const vn::sptr<vn::models::Shape>& shape,
                                               const kit::GeometryPlacement& placement) override;

    /**
     * @brief Replaces one visual geometry of a rigid object of this scene, committing one content change.
     *
     * @param owner        The rigid object whose body is edited.
     * @param visual_index The geometry's index in the object's visual list.
     * @param shape        The built shape; null is refused.
     * @param placement    The geometry's placement in the object's base frame.
     * @return The kit's answer; a change commits once.
     */
    [[nodiscard]] kit::EditResult setVisual(const vn::String& owner, std::size_t visual_index,
                                           const vn::sptr<vn::models::Shape>& shape,
                                           const kit::GeometryPlacement& placement) override;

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
        for (const vn::rptr<vn::robotics::workcell::SceneObject> object : workcell_->objects()) {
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
    void adoptSourceWorkcell(std::shared_ptr<vn::robotics::workcell::Workcell> workcell);

  private:
    std::shared_ptr<vn::robotics::workcell::Workcell> workcell_;

    /// Whether a drag has posed this workcell since it was last written. A `Commit` then records the gesture even when
    /// the state already holds its values, which is what a preview leaves behind (`2.30`).
    bool preview_pending_{ false };
};

} // namespace robotstudio
