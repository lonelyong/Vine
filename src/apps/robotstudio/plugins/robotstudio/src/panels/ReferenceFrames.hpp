#pragma once

#include <vector>

#include <QString>

#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>

#include "SceneSource.hpp"

class QComboBox;

namespace robotstudio
{

/**
 * @brief One frame a pose can be stated in: the frame and the name a picker shows.
 *
 * @details
 * - A PICKER NEEDS BOTH FACTS: the frame is what a write states, and the label is what the user reads; keeping them in
 *   one value is what lets the combo and the frame list be filled and searched by the same walk (`G4`).
 * - `frame` is BORROWED from the scene the list was built from: the workcell owns every frame, and the list is valid
 *   while that workcell lives - a rebuild drops it, exactly like the selection it is built beside (`C15`).
 */
struct ReferenceFrame {
    /// The frame the numbers are read in and written against; borrowed.
    vn::raw_ptr<const vn::robotics::kinematics::Frame> frame;
    /// The name a picker shows: the product's word for the world, else the owning object's name.
    QString label;
};

/**
 * @brief The frames a scene offers as a pose reference: the world frame, then every object's base frame.
 *
 * @details
 * - ONE LIST, TWO PICKERS: the teaching panel's end-effector rows and the object pose panel both ask the same scene for
 *   "what may a pose be stated against", so this is the one walk that answers it (`G1`). The world is first because a
 *   scene's root pose is the frame a user starts from, and each object contributes its base frame - the frame that
 *   states where the object is.
 * - The names come from the objects, not from the frames: an object's name is unique in a workcell, while several
 *   devices can carry a frame of the same name.
 *
 * @param source The scene to read; an empty scene offers the world frame and nothing else.
 * @return The frames, in document order, with the world frame first when the scene has a root.
 */
std::vector<ReferenceFrame> referenceFrames(const SceneSource& source);

/**
 * @brief One combo that offers a scene's reference frames, and answers which frame it states.
 *
 * @details
 * - ONE PICKER, TWO PANELS: both surfaces that state a six-number pose against a frame ask this one class, so the
 *   list, the fill and the "which frame is picked" lookup are stated once instead of once per panel (`G1`, `G5`).
 * - A REFILL NEVER ANNOUNCES: the combo's signals are blocked while it is refilled, so a collection change cannot be
 *   mistaken for a user's pick.
 * - THE SHOWN FRAME SURVIVES WHEN IT CAN: a refill keeps the frame the combo showed while the scene still offers it,
 *   otherwise it falls back to the first entry (the world frame), so a content refresh does not silently re-state a
 *   pose against the world (`G4`).
 * - IT OWNS NO FRAME: the entries are borrowed from the scene the combo was filled from, exactly like the list the
 *   walk answers (`C15`); the combo itself is the panel's, and must outlive the picker.
 */
class ReferenceFramePicker {
  public:
    /**
     * @brief Offers @p combo's entries.
     *
     * @param combo The combo the picker fills; borrowed, must outlive the picker (a panel's own child is).
     */
    explicit ReferenceFramePicker(QComboBox& combo);

  public:
    /**
     * @brief Re-reads the scene's frames into the combo, keeping the frame it showed when it survives.
     *
     * @param source The scene to read; an empty scene offers the world frame and nothing else.
     */
    void setScene(const SceneSource& source);

    /// The frame the combo states; null when it lists nothing.
    [[nodiscard]] vn::raw_ptr<const vn::robotics::kinematics::Frame> current() const;

    /// How many frames the combo lists.
    [[nodiscard]] int count() const;

    /// The index of the entry the combo states; -1 when it lists nothing.
    [[nodiscard]] int index() const;

    /**
     * @brief One entry's label.
     *
     * @param index The entry's index.
     * @return The label, or an empty string outside the list.
     */
    [[nodiscard]] QString label(int index) const;

    /**
     * @brief Picks one entry, as a click in the combo does.
     *
     * @param index The entry's index; an index outside the list is ignored.
     */
    void setCurrent(int index);

  private:
    QComboBox&                  combo_;
    std::vector<ReferenceFrame> frames_;
};

} // namespace robotstudio
