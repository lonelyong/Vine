#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include <QGridLayout>
#include <QLabel>
#include <QLocale>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <robotstudio/kit/Summaries.hpp>

#include "FactRow.hpp"
#include "PanelBase.hpp"
#include "SceneRenderView.hpp"

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.properties`: the document's facts and the selected object's, read-only (3.7).
 *
 * @details
 * - TWO BLOCKS, ONE SOURCE PER QUESTION: the document block (type, title, object/device/rigid/frame counts) is counted
 *   from the document's `SceneSource`; the selection block is `kit::deviceSummary` for a device and the rigid body's
 *   own vectors for a part. No fact is remembered by the panel, so an edit shows up on the next refresh (`G1`).
 * - READ-ONLY, AND THE DEVICE'S IDENTITY IS NOT HERE: the panel reports facts a pick is shown in; a device
 *   definition's metadata is its own subject with its own editor (`DeviceMetadataPanel`, `2.45`), so this panel does
 *   not list the same fields a second time (`G1`).
 * - THE ROWS ARE FIXED AND ONLY THEIR TEXT CHANGES: a row that carries no fact is hidden, never deleted. That is what
 *   lets this panel answer a scene's joint write, which is announced from inside the teaching panel's slider signal
 *   (a scene's pose is content, 2.7), without tearing down a widget from inside another widget's handler (`PanelBase`).
 * - A device's own facts (kind, counts, joint ranges) are the same numbers any other surface would need, so the panel
 *   asks `robotstudio::kit` for them instead of walking links again (`G1`).
 */
class SceneObjectInfoPanel final : public PanelBase {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit SceneObjectInfoPanel(QWidget* parent = nullptr);

  public:
    /**
     * @brief The value shown beside one caption.
     *
     * @param caption The English source caption (`"Name"`, `"Visuals"`, ...).
     * @return The value's text; empty when the row is hidden or the caption is unknown.
     */
    QString valueText(const char* caption) const
    {
        const FactRow* row = findFact(fields_, caption);
        return row != nullptr ? factText(*row) : QString();
    }

    /**
     * @brief Whether one row carries a fact right now.
     *
     * @param caption The English source caption.
     * @return true when the row is shown.
     */
    bool fieldVisible(const char* caption) const
    {
        const FactRow* row = findFact(fields_, caption);
        return row != nullptr && factVisible(*row);
    }

  protected:
    void rebuild() override;

    void onViewStateChanged() override;

  private:
    /// Every row this panel can show; the order is the order they are laid out in.
    enum class Field : std::size_t
    {
        Type,
        Title,
        Objects,
        Devices,
        RigidObjects,
        Coordinates,
        Frames,
        Name,
        Kind,
        Links,
        Joints,
        Dof,
        Visuals,
        Collisions,
        Ranges,
        Count,
    };

    /**
     * @brief The translated caption of one row.
     *
     * @param field The row.
     * @return Its caption.
     */
    static vn::String captionOf(Field field);

    /// Hides every row: the next write shows the ones that carry a fact.
    void hideAll()
    {
        hideFacts(fields_);
    }

    /// Shows one row with its value; an empty one leaves the row hidden, like every fact row.
    void setField(Field field, const QString& text)
    {
        showFact(fields_[static_cast<std::size_t>(field)], text);
    }

    void setField(Field field, const vn::String& text)
    {
        showFact(fields_[static_cast<std::size_t>(field)], text);
    }

    void setField(Field field, std::size_t count)
    {
        showFact(fields_[static_cast<std::size_t>(field)], count);
    }

    /**
     * @brief One device's joint ranges as `[lo, hi]` pairs.
     *
     * @param lower The lower bounds.
     * @param upper The upper bounds.
     * @return The text, one pair per degree of freedom.
     */
    static QString rangesText(const vn::robotics::kinematics::Q& lower, const vn::robotics::kinematics::Q& upper);

  private:
    std::array<FactRow, static_cast<std::size_t>(Field::Count)> fields_{};
};

} // namespace robotstudio
