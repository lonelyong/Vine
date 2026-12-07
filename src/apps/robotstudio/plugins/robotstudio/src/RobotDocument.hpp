#pragma once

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
#include <robotstudio/kit/SceneEdit.hpp>

namespace robotstudio
{

/**
 * @brief The scene one robot document shows, in the three facts a view needs to draw it posed.
 *
 * @details
 * - `root` is the frame the object list hangs from: a workcell's world frame for a scene document, a device's base
 *   frame for a device document. A pose is always asked relative to it, so the same walk serves both (`G1`).
 * - `objects` is a borrowed list; the document owns every object (through its workcell or its device), and the view
 *   only reads them. A document re-reads the list after each change rather than keeping one.
 * - `state` is the document's own state, posed on the same root: a state is per-session view data, not part of a
 *   definition, so the document owns it and the view borrows it (`G14`).
 * - All three pointers are valid while the document lives. Nothing here is a snapshot a caller may keep across a
 *   change: a view re-asks `RobotDocument::sceneSource()` after every `changed`.
 */
struct SceneSource {
    /// The frame every object is posed relative to; null for an empty document.
    vn::raw_ptr<const vn::robotics::kinematics::Frame> root;
    /// The objects to draw, borrowed in document order.
    std::vector<vn::raw_ptr<const vn::robotics::workcell::SceneObject>> objects;
    /// The state that poses every object and every link; null for an empty document.
    vn::raw_ptr<const vn::robotics::kinematics::State> state;
};

/**
 * @brief A document whose content is a posed robot scene.
 *
 * @details
 * - The product has two document types - one device definition, one workcell - and both present the same thing to
 *   the one view: a `SceneSource`. This type is that shared answer, so the view takes a `RobotDocument&` and the
 *   conversion knows two producers instead of the view knowing two document classes (`G1`, `G7`).
 * - It adds no content of its own: dirty flag, change signal, source and save policy stay `ContentDocument`'s. What it
 *   does add is the two answers a posing surface needs - the scene it shows, and whose format a joint write belongs to
 *   - so no panel has to ask which document class it holds (`G1`, `G7`).
 * - A future document type that shows a posed scene answers `sceneSource()` instead of adding a second view.
 */
class RobotDocument : public vn::appfw::ContentDocument {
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
     * - A SCENE'S JOINT VALUES ARE CONTENT: its package stores home and current q, so the write marks the scene dirty
     *   and fires `changed` once - "what changed is what a save writes" decided in one place (2.7).
     * - A STANDALONE DEVICE'S JOINT VALUES ARE VIEW STATE: `.vdevpkg` stores the definition only, so the write leaves
     *   the document clean and fires `poseChanged` instead. A view answers that by re-posing the nodes it already
     *   built (`reposeRobotScene`), which is what makes dragging a slider cheap (`G10`).
     * - The count check, the bounds and the "same values" answer belong to `kit::applyQ`; this class only decides what
     *   the result means for the document (`G1`, `G6`).
     *
     * @param device A motion device of this document's scene, taken from `sceneSource().objects`; one that belongs to
     *               another document is refused and changes nothing.
     * @param q      The joint values, one per degree of freedom, in `Device::joints()` order.
     * @return Whether the state changed, and the sentence to show when it did not.
     */
    [[nodiscard]] virtual kit::EditResult applyJointValues(const vn::robotics::workcell::MotionDevice& device,
                                                          const vn::robotics::kinematics::Q& q) = 0;

    /// Fired when the drawn pose changed but the content did not: a subscriber re-poses, it does not rebuild.
    vn::Signal<RobotDocument&> poseChanged;

  public:
    /**
     * @brief Whether this document may close now.
     *
     * @details
     * - The rule is `C10`'s and lives here once for both document types: a dirty document is refused only when it has
     *   a source a save could write. A new definition with no source has nothing a save would keep, so refusing it
     *   would trap the user in a document that cannot be written (`G3`); a dirty opened document is refused until the
     *   user saves, so a close cannot discard work silently.
     * - Asking the user is the application's job (backlog `RS9`); this answer only states whether closing is safe.
     *
     * @return true when the document is clean or has no source; false for a dirty document with a source.
     */
    bool canClose() const override
    {
        return !isDirty() || !source().valid();
    }

  protected:
    RobotDocument() = default;
};

} // namespace robotstudio
