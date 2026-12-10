#pragma once

#include <cstddef>
#include <filesystem>
#include <utility>
#include <vector>

#include <vine/Signal.hpp>
#include <vine/appfw/ContentDocument.hpp>
#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/robotics/workcell/Workcell.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>
#include <robotstudio/kit/ScannerEdit.hpp>
#include <robotstudio/kit/SceneEdit.hpp>

#include "SceneSource.hpp"

namespace robotstudio
{

/**
 * @brief What one joint write is for: the pose a hand is still moving, or the edit a finished gesture makes.
 *
 * @details
 * - `Preview` is a drag's live answer: the state moves so the picture follows the hand, and the document writes
 *   nothing - a scene stays clean and does not rebuild its scene graph per mouse move (`G10`, `2.30`).
 * - `Commit` is the end of a gesture, and the DOCUMENT's format decides what that means: a scene's package stores
 *   joint values, so it is content; a standalone device's does not, so it is view state (`2.7`, `2.11`).
 * - The two are one call and one parameter because they are one write with one meaning chosen by the caller; a second
 *   verb would be a second path to the same state (`G1`).
 */
enum class JointWrite
{
    /// Follow the hand: pose the state, keep the document as it is.
    Preview,
    /// The gesture ended: the document's own format decides what the write changes.
    Commit,
};

/**
 * @brief A document whose content is a posed robot scene.
 *
 * @details
 * - The product has two document types - one device definition, one workcell - and both present the same thing to
 *   the one view: a `SceneSource`. This type is that shared answer, so the view takes a `RoboticsDocument&` and the
 *   conversion knows two producers instead of the view knowing two document classes (`G1`, `G7`).
 * - It adds no content of its own: dirty flag, change signal, source and save policy stay `ContentDocument`'s. What it
 *   does add is the two answers a posing surface needs - the scene it shows, and whose format a joint write belongs to
 *   - so no panel has to ask which document class it holds (`G1`, `G7`).
 * - A future document type that shows a posed scene answers `sceneSource()` instead of adding a second view.
 */
class RoboticsDocument : public vn::appfw::ContentDocument {
  public:
    /**
     * @brief Answers the scene this document shows, posed at its current state.
     *
     * @return The source; its pointers stay valid while this document lives.
     */
    [[nodiscard]] virtual SceneSource sceneSource() const = 0;

    /**
     * @brief The device whose DEFINITION this document is, when it is one.
     *
     * @details
     * - A device document shows one definition; a scene document shows instances and owns no definition. The builder's
     *   surfaces (a chain list, a link's facts) ask this instead of testing the document class, so "which definition
     *   does this document edit" is answered in one place (`G1`, `G7`).
     *
     * @return The device; null for a document that is not a single definition.
     */
    [[nodiscard]] virtual vn::raw_ptr<const vn::robotics::workcell::Device> definitionDevice() const
    {
        return nullptr;
    }

    /**
     * @brief The workcell this document's CONTENT is, when its content is one.
     *
     * @details
     * - The question is the scene counterpart of `definitionDevice()`: a scene document IS one workcell, while a device
     *   document is one definition that owns no workcell. A surface that adds, removes or mounts objects asks this
     *   instead of testing the document class, so "what does a scene edit act on" is answered in one place (`G1`).
     *
     * @return The workcell; null when the document is not a scene.
     */
    [[nodiscard]] virtual vn::raw_ptr<vn::robotics::workcell::Workcell> workcell() const
    {
        return nullptr;
    }

    /**
     * @brief Poses one motion device of this document, and announces what this document's FORMAT makes of the write.
     *
     * @details
     * - A SCENE'S JOINT VALUES ARE CONTENT: its package stores home and current q, so a `Commit` marks the scene dirty
     *   and fires `changed` once - "what changed is what a save writes" decided in one place (2.7).
     * - A PREVIEW NEVER WRITES: it poses the state and fires `poseChanged`, so a drag moves the picture without
     *   rebuilding it or dirtying the document; the release is the one `Commit` that gesture makes (2.30, `G10`).
     * - A STANDALONE DEVICE'S JOINT VALUES ARE VIEW STATE: `.rsdev` stores the definition only, so both flavours leave
     *   the document clean and fire `poseChanged` - a view answers that by re-posing the nodes it already built
     *   (`reposeScene`).
     * - The count check, the bounds and the "same values" answer belong to `kit::applyQ`; this class only decides what
     *   the result means for the document (`G1`, `G6`).
     *
     * @param device A motion device of this document's scene, taken from `sceneSource().objects`; one that belongs to
     *               another document is refused and changes nothing.
     * @param q      The joint values, one per degree of freedom, in `Device::joints()` order.
     * @param write  Whether the hand is still moving (`Preview`) or the gesture ended (`Commit`).
     * @return Whether the state changed, and the sentence to show when it did not.
     */
    [[nodiscard]] virtual kit::EditResult applyJointValues(const vn::robotics::workcell::MotionDevice& device,
                                                          const vn::robotics::kinematics::Q& q, JointWrite write) = 0;

    /**
     * @brief Places one scene object's base frame at a pose stated in a reference frame.
     *
     * @details
     * - THE SCENE'S POSE EDIT, ONE VERB: the six numbers and the reference frame travel as the kit's `ObjectPose`, and
     *   the kit composes them into the object's parent frame (`2.44`). A document that is not a workcell has no scene
     *   object to place, so the family's default refuses; a scene commits one content change through its own edit rule
     *   (`2.19`).
     * - The pose is CONTENT for a scene (its package writes each object's origin), so this is a document verb a live
     *   field calls, not a view-state write (`2.7`, `C8`).
     *
     * @param owner The scene object to place, in this document's vocabulary (a scene object's name).
     * @param pose  The six numbers and the reference frame they are stated in.
     * @return Whether the object moved, and the sentence to show when it did not.
     */
    [[nodiscard]] virtual kit::EditResult setObjectPose(const vn::String& owner, const kit::ObjectPose& pose)
    {
        static_cast<void>(owner);
        static_cast<void>(pose);
        return { false, false, vn::String(u8"this document holds no scene object to place") };
    }

    /**
     * @brief Appends one collision body to a rigid-body owner of THIS document.
     *
     * @details
     * - ONE VERB, TWO OWNERS: the collision command states a body and never names a document type; the family answers
     *   what its own content makes of the edit (`G1`, `G9`). A device document reads `owner` as a LINK name and installs
     *   the edited definition (`2.16`); a scene document reads it as a SCENE OBJECT name, requires a `RigidObject`, and
     *   commits one content change (`2.19`, `2.33`).
     * - The body itself is built by the kit's one rule, and each answer is the document's one edit rule -
     *   `DeviceDocument::applyDefinitionEdit()` or `WorkcellDocument::applyContentEdit()` - so the two answers differ
     *   only in which body they address and how a change is announced.
     *
     * @param owner     The rigid body's owner, in this document's vocabulary (a link name or a scene object name).
     * @param shape     The built shape; null is refused.
     * @param placement Where it sits in the owner's base frame.
     * @return Whether the geometry was appended, and the sentence to show when it was not.
     */
    [[nodiscard]] virtual kit::EditResult addCollision(const vn::String& owner,
                                                       const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                       const kit::GeometryPlacement& placement) = 0;

    /**
     * @brief Appends one visual geometry to a rigid-body owner of THIS document.
     *
     * @details
     * - The visual counterpart of `addCollision()`: the same owner vocabulary and the same per-document commit rule,
     *   appending to `IRigidBody::visuals()`.
     * - It states no material: binding a library entry is `assign_visual_material`'s separate edit.
     *
     * @param owner     The rigid body's owner, in this document's vocabulary.
     * @param shape     The built shape; null is refused.
     * @param placement Where it sits in the owner's base frame.
     * @return Whether the geometry was appended, and the sentence to show when it was not.
     */
    [[nodiscard]] virtual kit::EditResult addVisual(const vn::String& owner,
                                                   const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                   const kit::GeometryPlacement& placement) = 0;

    /**
     * @brief Removes one collision geometry from a rigid-body owner of THIS document.
     *
     * @details
     * - The same owner vocabulary and the same per-document commit rule as `addCollision()`; the body is addressed by
     *   its index in the owner's collision list, the order a surface lists.
     *
     * @param owner           The rigid body's owner, in this document's vocabulary.
     * @param collision_index The geometry's index in the owner's collision list.
     * @return Whether the geometry was removed, and the sentence to show when it was not.
     */
    [[nodiscard]] virtual kit::EditResult removeCollision(const vn::String& owner, std::size_t collision_index) = 0;

    /**
     * @brief Removes one visual geometry from a rigid-body owner of THIS document.
     *
     * @details
     * - The visual counterpart of `removeCollision()`: the index is the order the owner's visual list shows.
     *
     * @param owner        The rigid body's owner, in this document's vocabulary.
     * @param visual_index The geometry's index in the owner's visual list.
     * @return Whether the geometry was removed, and the sentence to show when it was not.
     */
    [[nodiscard]] virtual kit::EditResult removeVisual(const vn::String& owner, std::size_t visual_index) = 0;

    /**
     * @brief Replaces one collision geometry of a rigid-body owner of THIS document, keeping its index.
     *
     * @details
     * - THE SAME OWNER VOCABULARY AS `addCollision()`: a device document reads `owner` as a LINK name and installs the
     *   edited definition; a scene document reads it as a SCENE OBJECT name and commits one content change (`2.33`).
     * - An edit that states what the body already holds answers `changed == false`, so a surface that re-applies its
     *   form does not dirty the document (`G4`).
     *
     * @param owner           The rigid body's owner, in this document's vocabulary.
     * @param collision_index The geometry's index in the owner's collision list.
     * @param shape           The built shape; null is refused.
     * @param placement       The geometry's placement in the owner's base frame.
     * @return Whether the geometry was replaced, and the sentence to show when it was not.
     */
    [[nodiscard]] virtual kit::EditResult setCollision(const vn::String& owner, std::size_t collision_index,
                                                       const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                       const kit::GeometryPlacement& placement) = 0;

    /**
     * @brief Replaces one visual geometry of a rigid-body owner of THIS document, keeping its index and material.
     *
     * @details
     * - The visual counterpart of `setCollision()`: the same owner vocabulary and per-document commit rule.
     * - The visual keeps the library entry it draws with; binding an entry is `assign_visual_material`.
     *
     * @param owner        The rigid body's owner, in this document's vocabulary.
     * @param visual_index The geometry's index in the owner's visual list.
     * @param shape        The built shape; null is refused.
     * @param placement    The geometry's placement in the owner's base frame.
     * @return Whether the geometry was replaced, and the sentence to show when it was not.
     */
    [[nodiscard]] virtual kit::EditResult setVisual(const vn::String& owner, std::size_t visual_index,
                                                  const vn::intrusive_ptr<vn::models::Shape>& shape,
                                                  const kit::GeometryPlacement& placement) = 0;

    /**
     * @brief Replaces the metadata of the device definition this document holds.
     *
     * @details
     * - A DEFINITION'S METADATA IS DEFINITION CONTENT: the device panel edits its fields in place, and each finished
     *   edit is one clone-and-install through the kit (`2.16`, `2.45`). A document that is not a definition has no
     *   metadata to write, so the family's default refuses and a scene's selected instance stays read-only.
     * - One verb for the whole metadata, not one per field: the kit states it as one value, and a field the panel does
     *   not show (a timestamp) must survive the edit (`G1`).
     *
     * @param metadata The complete metadata to store.
     * @return Whether the definition was installed, and the sentence to show when it was not.
     */
    [[nodiscard]] virtual kit::EditResult setMetadata(const vn::robotics::workcell::DeviceMetadata& metadata)
    {
        static_cast<void>(metadata);
        return { false, false, vn::String(u8"this document holds no device definition to edit") };
    }

    /**
     * @brief Replaces the additional (misc) parameters of the device definition this document holds.
     *
     * @details
     * - The same rule as `setMetadata()`: definition content, one clone-and-install, and a family default that refuses
     *   for a document that is not a definition. The map is stored verbatim; the kit checks only an empty key.
     *
     * @param parameters The complete key/value map to store.
     * @return Whether the definition was installed, and the sentence to show when it was not.
     */
    [[nodiscard]] virtual kit::EditResult
    setAdditionalParameters(const vn::robotics::workcell::DeviceData::AdditionalParameters& parameters)
    {
        static_cast<void>(parameters);
        return { false, false, vn::String(u8"this document holds no device definition to edit") };
    }

    /**
     * @brief Gives one link of a scanner definition its optical role, or clears it.
     *
     * @details
     * - A SCANNER'S PARTS ARE DEFINITION CONTENT: a camera or a projector lives in the definition's `ScannerData` and
     *   is stored by the file (`2.46`), so the write is the same clone-and-install as every other definition edit, and
     *   a document that is not a definition refuses.
     * - One verb for the whole role because the file stores at most one part per frame: installing a camera where a
     *   projector was IS a switch, and splitting it would let a caller leave two parts on one frame (`G1`, `G4`).
     *
     * @param link_name The link that takes the role.
     * @param role      The role to store; `None` clears it.
     * @return Whether the definition was installed, and the sentence to show when it was not.
     */
    [[nodiscard]] virtual kit::EditResult setLinkRole(const vn::String& link_name, kit::LinkRole role)
    {
        static_cast<void>(link_name);
        static_cast<void>(role);
        return { false, false, vn::String(u8"this document holds no device definition to edit") };
    }

    /**
     * @brief Replaces the pinhole numbers of one link's camera or projector.
     *
     * @details
     * - The same rule as `setLinkRole()`: a part's numbers are definition content, and the document owns the one
     *   place that turns an edit into an install (`2.16`, `2.46`).
     *
     * @param link_name The link whose part is edited.
     * @param spec      The resolution, clip planes and design intrinsics to store.
     * @return Whether the definition was installed, and the sentence to show when it was not.
     */
    [[nodiscard]] virtual kit::EditResult setPinhole(const vn::String& link_name, const kit::PinholeSpec& spec)
    {
        static_cast<void>(link_name);
        static_cast<void>(spec);
        return { false, false, vn::String(u8"this document holds no device definition to edit") };
    }

    /**
     * @brief Replaces the measurement volume of a scanner definition.
     *
     * @details
     * - One value for the origin frame and the three view planes, because that is what the definition stores and what
     *   the device information panel edits (`2.46`, `2.47`).
     *
     * @param parameters The volume to store; its bound frame pointer is ignored.
     * @return Whether the definition was installed, and the sentence to show when it was not.
     */
    [[nodiscard]] virtual kit::EditResult
    setMeasurementParameters(const vn::robotics::workcell::Scanner::MeasurementParameters& parameters)
    {
        static_cast<void>(parameters);
        return { false, false, vn::String(u8"this document holds no device definition to edit") };
    }

    /// Fired when the drawn pose changed but the content did not: a subscriber re-poses, it does not rebuild.
    vn::Signal<RoboticsDocument&> poseChanged;

  public:
    /**
     * @brief The document's registered type id and the name its tab shows.
     *
     * @details
     * - BOTH ARE THE DOCUMENT'S, NOT THE COMMAND'S: the type id comes from the class that registered it and the name
     *   from the opener, and no surface re-derives either (`G1`). A robot document is named once, when it is built.
     *
     * @return The type id, or the display name.
     */
    [[nodiscard]] vn::String typeId() const final
    {
        return vn::String(type_id_);
    }

    /// The name a tab and the window title show.
    [[nodiscard]] vn::String title() const final
    {
        return name_;
    }

    /**
     * @brief Writes this document's content through its own format, back to the source it was opened from.
     *
     * @return true when the package was written; false when there is no source or the write failed.
     */
    bool save() final
    {
        // One write path: writing to the recorded source is a save-as to the source it already has.
        return saveAs(source());
    }

    /**
     * @brief Writes the content at `source` through the document's format and records it on success.
     *
     * @details
     * - THE RECORDING IS THE SHARED HALF: the format writes (`writeSource`), and only a write that succeeded becomes
     *   the source and clears dirty. A refused write leaves both alone, which is what lets the user answer the same
     *   save-as question again (`C25`).
     * - The format rule is the document's (`writeSource`), so a third document type states how it writes instead of
     *   copying this recording.
     *
     * @param source The file to write; an invalid source is refused.
     * @return true when the package was written and recorded; false otherwise.
     */
    bool saveAs(const vn::appfw::DocumentSource& source) final;

    /**
     * @brief The extensions a save of this document writes, as the kit's save list states them.
     *
     * @return The extensions, without the dot; the same list the writer and a save-as picker read.
     */
    [[nodiscard]] std::vector<vn::String> saveExtensions() const final
    {
        return saveFormat();
    }

    /**
     * @brief Re-reads this document's source through its own format and adopts the content: the inverse of `save()`.
     *
     * @details
     * - RELOAD IS THE FORMAT'S RULE, NOT A COMMAND'S: reading a device package and reading a workcell package differ
     *   only in the kit call the document itself owns, so a command that asks the document family answers every type
     *   without naming one (`G9`). The `reload_document` command is that caller.
     * - A FAILED READ CHANGES NOTHING: the document keeps its content, its source and its dirty flag (`R4`).
     *
     * @return Whether the content was replaced, and why not; a reload that happened answered `changed == true`.
     */
    [[nodiscard]] virtual kit::EditResult reload() = 0;

    /// The one state that poses this document's scene; set up by the document on its own root frame.
    [[nodiscard]] vn::robotics::kinematics::State& state()
    {
        return state_;
    }

    /// The one state that poses this document's scene.
    [[nodiscard]] const vn::robotics::kinematics::State& state() const
    {
        return state_;
    }

  protected:
    /**
     * @brief Builds the identity every robot document has: its name, its type and where its content came from.
     *
     * @param name    The display name; a document is named once, when it is built.
     * @param source  Where the content came from; invalid for content with no file.
     * @param type_id The type the document registers under (its class's `kTypeId`).
     */
    RoboticsDocument(vn::String name, vn::appfw::DocumentSource source, const char8_t* type_id);

    /**
     * @brief Writes the content as this document's format writes it.
     *
     * @details
     * - A refusal is the format's: the override logs its own sentence and answers false; the base records nothing.
     *
     * @param path The file to write; already checked to name a save format by the caller.
     * @return true when the format wrote the file.
     */
    [[nodiscard]] virtual bool writeSource(const std::filesystem::path& path) = 0;

    /**
     * @brief The extension list a save of this document writes.
     *
     * @return `kit::deviceSaveExtensions()` / `kit::workcellSaveExtensions()`; never the read-only loose form.
     */
    [[nodiscard]] virtual std::vector<vn::String> saveFormat() const = 0;

  protected:
    /// Poses the scene; one per document, set up on the document's own root frame (2.3).
    vn::robotics::kinematics::State state_;

  private:
    vn::String      name_;
    const char8_t* type_id_;
};

} // namespace robotstudio
