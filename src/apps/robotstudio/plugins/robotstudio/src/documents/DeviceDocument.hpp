#pragma once

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/logging/Log.hpp>
#include <vine/robotics/kinematics/QState.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/Ptr.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>
#include <robotstudio/kit/Load.hpp>

#include "RoboticsDocument.hpp"

namespace robotstudio
{

/**
 * @brief One device definition opened in this product.
 *
 * @details
 * - The document owns the device and the scene state that poses it; the state is set up on the device's base frame, so
 *   `Device::getQ(state)` / `setQ(q, state)` address one tree.
 * - Posing the device is VIEW state: an `.rsdev` stores the definition, not a joint configuration, so only a
 *   definition edit (a later capability) dirties this document.
 * - Saving writes the definition back through the source the opener recorded.
 */
class DeviceDocument final : public RoboticsDocument {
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
    DeviceDocument(vn::String name, vn::appfw::DocumentSource source, std::shared_ptr<vn::robotics::workcell::Device> device);

  public:
    /**
     * @brief Re-reads this definition from its source through its registered format's `read` and adopts it.
     *
     * @details
     * - RELOAD IS THE FORMAT'S RULE: the `rsdev` format's `read` is the one rule a device package and a loose device
     *   XML share, and the command that reloads asks the document family instead of branching on the type (`2.27`).
     * - The readable codec is resolved by the file flow (the document's recorded format first, else the type-scoped
     *   file suffix); the format's `read` answers the `LoadedDevicePayload` this document adopts.
     * - A failed read leaves the content, the source and the dirty flag alone (`R4`).
     *
     * @param documents The manager whose format registry resolves the readable codec; borrowed.
     * @return Whether the content was replaced, and why not.
     */
    [[nodiscard]] kit::EditResult reload(vn::appfw::DocumentManager& documents) override;

  public:
    /**
     * @brief Returns the device this document owns.
     *
     * @return The device; null for an empty document.
     */
    vn::rptr<vn::robotics::workcell::Device> device() const
    {
        return device_.get();
    }

    /**
     * @brief Returns the shared owner of the device: what the type's content payload carries.
     *
     * @return The device the document owns; null for an empty document.
     */
    std::shared_ptr<vn::robotics::workcell::Device> sharedDevice() const
    {
        return device_;
    }

    /**
     * @brief This document IS one definition, so the builder's surfaces may name its device (`2.17`).
     *
     * @return The device; null for an empty document.
     */
    vn::rptr<const vn::robotics::workcell::Device> definitionDevice() const override
    {
        return device_.get();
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
    SceneSource sceneSource() const override;

    /**
     * @brief Poses the device and announces a POSE change only: the definition is untouched (2.7).
     *
     * @details
     * - `.rsdev` stores the definition, not a joint configuration, so a pose is view state: it fires `poseChanged`
     *   and never `changed`, and the document stays clean.
     * - Both flavours answer the same here - a preview and a release are one kind of change for this format - so the
     *   parameter is ignored rather than branching (`2.11`).
     *
     * @param device The device to pose; must be this document's own device.
     * @param q      The joint values, one per degree of freedom.
     * @param write  Whether the hand is still moving; both flavours pose the view only.
     * @return Whether the state changed, and why not.
     */
    [[nodiscard]] kit::EditResult applyJointValues(const vn::robotics::workcell::MotionDevice& device,
                                                   const vn::robotics::kinematics::Q& q, JointWrite write) override;

    /**lies one kit definition edit to the definition this document owns and installs the result.
     *
     * @details
     * - THE DEVICE COUNTERPART OF `WorkcellDocument::applyContentEdit()`: the kit call is invoked with the definition
     *   the document holds, and this class alone decides what its answer means for the document (`G1`, `G6`). The call
     *   happens HERE, so a command never dereferences `device()` to build the edit itself.
     * - A refusal - a null definition - answers the kit's sentence; a no-op installs nothing, because installing
     *   replaces every joint frame and dirties the document for nothing (`G3`, `G10`); a change goes through
     *   `installDefinition()`, the one place that hands a definition to `Device::init()` (`2.16`).
     *
     * @tparam Edit `(const vn::robotics::workcell::Device&) -> kit::DefinitionEditResult`.
     *
     * @param edit The kit call, invoked with this document's device.
     * @return The kit's answer, or this document's sentence when there is nothing to edit.
     */
    template <typename Edit>
    [[nodiscard]] kit::EditResult applyDefinitionEdit(Edit&& edit)
    {
        if (device_ == nullptr) {
            return { false, false, vn::String(u8"the document has no device definition to edit") };
        }
        kit::DefinitionEditResult result = edit(*device_);
        if (result.definition == nullptr) {
            return { false, false, std::move(result.reason) };
        }
        if (!result.changed) {
            return { true, false, {} };
        }
        return installDefinition(std::move(result.definition));
    }

    /**
     * @brief Appends one collision geometry to a LINK of this document's definition and installs the result.
     *
     * @details
     * - A link's body is part of the definition, so the edit is `kit::addLinkCollision()` applied through
     *   `applyDefinitionEdit()`: a complete new definition replaces the live one and the document announces one
     *   content change (`2.16`, `2.33`).
     *
     * @param owner     The link that receives the geometry; unknown names are refused by the kit.
     * @param shape     The built shape; null is refused.
     * @param placement Where it sits in the link's base frame.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult addCollision(const vn::String& owner,
                                               const vn::sptr<vn::models::Shape>& shape,
                                               const kit::GeometryPlacement& placement) override;

    /**
     * @brief Appends one visual geometry to a LINK of this document's definition and installs the result.
     *
     * @param owner     The link that receives the geometry.
     * @param shape     The built shape; null is refused.
     * @param placement Where it sits in the link's base frame.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult addVisual(const vn::String& owner,
                                           const vn::sptr<vn::models::Shape>& shape,
                                           const kit::GeometryPlacement& placement) override;

    /**
     * @brief Removes one collision geometry from a LINK of this document's definition and installs the result.
     *
     * @param owner           The link that loses the geometry.
     * @param collision_index The geometry's index in the link's collision list.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult removeCollision(const vn::String& owner, std::size_t collision_index) override;

    /**
     * @brief Removes one visual geometry from a LINK of this document's definition and installs the result.
     *
     * @param owner        The link that loses the geometry.
     * @param visual_index The geometry's index in the link's visual list.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult removeVisual(const vn::String& owner, std::size_t visual_index) override;

    /**
     * @brief Replaces one collision geometry of a LINK of this document's definition and installs the result.
     *
     * @details
     * - `kit::setLinkCollision()` applied through `applyDefinitionEdit()`: a complete new definition replaces the live
     *   one and the document announces one content change (`2.16`, `2.33`).
     * - The index is the row a surface lists, so the geometry keeps its place in the link's list.
     *
     * @param owner           The link whose body is edited; unknown names are refused by the kit.
     * @param collision_index The geometry's index in the link's collision list.
     * @param shape           The built shape; null is refused.
     * @param placement       The geometry's placement in the link's base frame.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult setCollision(const vn::String& owner, std::size_t collision_index,
                                               const vn::sptr<vn::models::Shape>& shape,
                                               const kit::GeometryPlacement& placement) override;

    /**
     * @brief Replaces one visual geometry of a LINK of this document's definition and installs the result.
     *
     * @param owner        The link whose body is edited.
     * @param visual_index The geometry's index in the link's visual list.
     * @param shape        The built shape; null is refused.
     * @param placement    The geometry's placement in the link's base frame.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult setVisual(const vn::String& owner, std::size_t visual_index,
                                           const vn::sptr<vn::models::Shape>& shape,
                                           const kit::GeometryPlacement& placement) override;

    /**
     * @brief Replaces this definition's metadata and installs the result.
     *
     * @details
     * - `kit::setMetadata()` applied through `applyDefinitionEdit()`: the metadata is definition content, so the edit
     *   produces a complete new definition and the document announces one content change (`2.16`, `2.45`).
     * - The install also re-applies the recorded IK solver preference to the rebuilt kinematics, so a solver the panel
     *   changes takes effect on the installed device.
     *
     * @param metadata The complete metadata to store.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult setMetadata(const vn::robotics::workcell::DeviceMetadata& metadata) override;

    /**
     * @brief Replaces this definition's additional parameters and installs the result.
     *
     * @param parameters The complete key/value map to store.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult
    setAdditionalParameters(const vn::robotics::workcell::DeviceData::AdditionalParameters& parameters) override;

    /**
     * @brief Gives one link its optical role in this scanner definition.
     *
     * @details
     * - `kit::setLinkRole()` applied through `applyDefinitionEdit()`: the part lives in the definition's
     *   `ScannerData`, so the edit installs a complete new definition and `Scanner::init()` rebuilds the part views
     *   and binds every frame by name (`2.46`).
     *
     * @param link_name The link that takes the role.
     * @param role      The role to store; `None` clears it.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult setLinkRole(const vn::String& link_name, kit::LinkRole role) override;

    /**
     * @brief Replaces the pinhole numbers of one link's camera or projector.
     *
     * @param link_name The link whose part is edited.
     * @param spec      The numbers to store.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult setPinhole(const vn::String& link_name, const kit::PinholeSpec& spec) override;

    /**
     * @brief Replaces this scanner definition's measurement volume.
     *
     * @param parameters The volume to store.
     * @return Whether the definition was installed, and why not.
     */
    [[nodiscard]] kit::EditResult
    setMeasurementParameters(const vn::robotics::workcell::Scanner::MeasurementParameters& parameters) override;

    /**
     * @brief Installs a complete definition, re-poses the state and announces one content change.
     *
     * @details
     * - A definition edit never mutates the live one: the kit builds a complete new `DeviceData` (a clone plus the
     *   edit), and this is the one place that hands it to `Device::init()` - which validates it, rebuilds the link and
     *   joint views and replaces the joint frames (`2.16`). Callers reach it through `applyDefinitionEdit()`, which owns
     *   the refusal / no-op rule above it.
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
    [[nodiscard]] kit::EditResult installDefinition(std::unique_ptr<vn::robotics::workcell::DeviceData> definition);

    /**
     * @brief Installs content that now equals its source (a reload): replaces the device, re-poses at its base frame and
     *        announces once with the document clean.
     *
     * @param device The device the source just produced; null is an empty document.
     */
    void adoptSourceDevice(std::shared_ptr<vn::robotics::workcell::Device> device);

  private:
    std::shared_ptr<vn::robotics::workcell::Device> device_;
};

} // namespace robotstudio
