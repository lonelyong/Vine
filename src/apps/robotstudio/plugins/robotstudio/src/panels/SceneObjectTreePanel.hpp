#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

#include <QGridLayout>
#include <QHeaderView>
#include <QLocale>
#include <QMenu>
#include <QPoint>
#include <QString>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/geom/spatial/Aabb.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>

#include <robotstudio/kit/Chain.hpp>

#include "FactRow.hpp"
#include "PanelBase.hpp"
#include "SceneRenderView.hpp"
#include "SceneBuild.hpp"

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.structure`: the current document's objects as rows, with visibility and a selection readout.
 *
 * @details
 * - ROWS ARE THE DOCUMENT'S OWN TREE (2.10): for a scene, every object in frame-tree order (the world frame excluded,
 *   because it is not a row the user can pick); under a device, the link/joint chain it is built from. Nothing is
 *   cached: every content change clears and rebuilds the rows, which is what keeps a removed object from leaving a row
 *   behind (`P6`).
 * - THE PANEL OWNS NO STATE: the check box writes `SceneRenderView::setObjectVisible` and the row click calls
 *   `selectObject`; both live in the view, so the document stays clean and a rebuild of the picture keeps them (`2.9`).
 * - A SELECTION IS FOLLOWED BOTH WAYS: picking in the picture selects the row (and the link row when a leaf was picked),
 *   and clicking a row selects in the picture. `onViewStateChanged()` only moves the selection marker and refreshes the
 *   readout - it never rebuilds rows, so the user's expanded branches survive.
 * - The readout answers in the document's frame: the pose comes from `Frame::frameInFrame(object, source.root, state)`
 *   and the size from the box the view itself would frame, so the numbers match what is on screen.
 * - The row's context menu is the scene's edit surface, and it binds names only: Import, Add coordinate, Rename, Mount
 *   and Remove dispatch `add_rigid_object`, `add_device`, `add_coordinate`, `rename_object`, `mount_object` and
 *   `remove_object`, so the panel has one writer and every surface (the ribbon, a script) reaches the same rule
 *   (`2.12`, `C8`). The verbs exist only for a scene document, because a device definition owns no workcell to edit.
 */
class SceneObjectTreePanel final : public PanelBase {
  public:
    /**
     * @brief Builds the panel.
     *
     * @param parent Passed to the panel's widget; a dock re-parents it when it takes the panel over.
     */
    explicit SceneObjectTreePanel(QWidget* parent = nullptr);

  public:
    /// Number of rows, in the order they are shown (a parent before its children).
    int rowCount() const
    {
        return static_cast<int>(rows_.size());
    }

    /// The row's name column.
    QString rowText(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr ? item->text(0) : QString();
    }

    /// The row's kind column ("Device", "Rigid object", "Link", or the joint type).
    QString rowKind(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr ? item->text(1) : QString();
    }

    /// Whether the row's check box is on; a link/joint row is never checkable and answers false.
    bool rowChecked(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr && item->checkState(0) == Qt::Checked;
    }

    /// Whether the row carries the selection marker.
    bool rowSelected(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr && item->isSelected();
    }

    /// Clicks a row the way a mouse click does: the view takes the selection, the panel follows it.
    void clickRow(int row)
    {
        clickItem(itemAt(row));
    }

    /// Toggles the row's check box through the same path a user's click takes.
    void toggleRow(int row, bool visible)
    {
        if (QTreeWidgetItem* item = itemAt(row)) {
            item->setCheckState(0, visible ? Qt::Checked : Qt::Unchecked); // goes through itemChanged
        }
    }

    /// The "Selected" readout.
    QString selectedText() const
    {
        return factText(selected_);
    }

    /// The "Pose" readout (translation in the document's root frame).
    QString poseText() const
    {
        return factText(pose_);
    }

    /// The "Size" readout (the box the view would frame).
    QString sizeText() const
    {
        return factText(size_);
    }

    /// Whether the current document is a scene whose objects these verbs can edit.
    bool isEditableScene() const
    {
        return document() != nullptr && document()->workcell() != nullptr;
    }

    /// The context menu's Import entry: asks the declared form of `add_rigid_object`.
    void requestImportObject()
    {
        runCommandFromUi(u8"add_rigid_object");
    }

    /// The context menu's Import device entry: asks the declared form of `add_device`.
    void requestImportDevice()
    {
        runCommandFromUi(u8"add_device");
    }

    /// The context menu's Add coordinate entry: asks the declared form of `add_coordinate`.
    void requestAddCoordinate()
    {
        runCommandFromUi(u8"add_coordinate");
    }

    /// The context menu's Rename entry: asks the declared form of `rename_object`.
    void requestRenameObject()
    {
        runCommandFromUi(u8"rename_object");
    }

    /// The context menu's Mount entry: asks the declared form of `mount_object`.
    void requestMountObject()
    {
        runCommandFromUi(u8"mount_object");
    }

    /**
     * @brief The context menu's Remove entry for one row, through `remove_object`.
     *
     * @param row The row (an object row; a link or joint row names the device itself).
     * @return true when the object was removed; false when it was refused or the row names no object.
     */
    bool removeObjectRow(int row)
    {
        const RowInfo* found = rowOf(itemAt(row));
        return found != nullptr && found->object != nullptr && removeObject(found->object->name());
    }

  protected:
    void rebuild() override;

    void onViewStateChanged() override;

  private:
    /// What one row stands for; a borrowed object and, inside a device, the link it names.
    struct RowInfo {
        QTreeWidgetItem*                             item{ nullptr };
        vn::raw_ptr<const vn::robotics::workcell::SceneObject> object{ nullptr };
        /// Index into `Device::links()`, or `kNoLink` for the object row itself.
        std::uint32_t link{ kNoLink };
    };

    /**
     * @brief Adds one object row and its children.
     *
     * @param parent   The parent row, or null for a top-level object.
     * @param source   The document's scene (borrowed for the call).
     * @param view     The view, or null when the document is not presented.
     * @param index    Index of the object in `source.objects`.
     * @param children Per-object child indices, resolved once per rebuild.
     */
    void addObjectRow(QTreeWidgetItem* parent, const SceneSource& source, const SceneRenderView* view, std::size_t index,
                      const std::vector<std::vector<std::size_t>>& children);

    /**
     * @brief Adds the link/joint chain of a device under its object row.
     *
     * @details
     * - The rows are the kit's chain walk (2.25) - the same order the link list shows - so the two surfaces cannot
     *   disagree about which joint carries which link.
     *
     * @param parent  The device's row.
     * @param object  The device as a scene object.
     * @param device  The device whose chain to show.
     */
    void addChainRows(QTreeWidgetItem* parent, vn::raw_ptr<const vn::robotics::workcell::SceneObject> object,
                      const vn::robotics::workcell::Device& device);

    /**
     * @brief Adds a row for one row record.
     *
     * @param parent The parent row, or null for a top-level row.
     * @param text   The name column.
     * @param kind   The kind column.
     * @param object The object the row selects.
     * @param link   The link inside it, or `kNoLink`.
     * @param checkable Whether the row carries a visibility check box (object rows only).
     * @param checked The initial check state (object rows only).
     * @return The new row's item.
     */
    QTreeWidgetItem* addRow(QTreeWidgetItem* parent, const QString& text, const QString& kind,
                            vn::raw_ptr<const vn::robotics::workcell::SceneObject> object, std::uint32_t link,
                            bool checkable, bool checked);

    /// Moves the selection marker to the view's selection and refreshes the readout.
    void syncSelection();

    /// Writes the readout for the view's selection.
    void updateReadout();

    /// Forwards a row click to the view as a selection.
    void clickItem(QTreeWidgetItem* item);

    /// Forwards a check-box change to the view as a visibility decision.
    void onItemChanged(QTreeWidgetItem* item);

    /// Opens the scene's edit menu at @p position and dispatches the chosen entry.
    void showContextMenu(const QPoint& position);

    /**
     * @brief Removes one object through `remove_object`.
     *
     * @param name The object name; a name rather than a pointer, because the edit destroys what it names.
     * @return true when the command succeeded.
     */
    bool removeObject(const vn::String& name);

    /// The row behind an item, or null.
    [[nodiscard]] const RowInfo* rowOf(const QTreeWidgetItem* item) const
    {
        if (item == nullptr) {
            return nullptr;
        }
        const int row = item->data(0, Qt::UserRole).toInt();
        return row >= 0 && row < static_cast<int>(rows_.size()) ? &rows_[static_cast<std::size_t>(row)] : nullptr;
    }

    [[nodiscard]] QTreeWidgetItem* itemAt(int row) const
    {
        return row >= 0 && row < static_cast<int>(rows_.size()) ? rows_[static_cast<std::size_t>(row)].item : nullptr;
    }

    /**
     * @brief The kind column of one scene object.
     *
     * @param object The object to name.
     * @return The translated kind.
     */
    static QString objectKindText(const vn::robotics::workcell::SceneObject& object);

    /**
     * @brief Formats three doubles for a readout.
     *
     * @param x X component.
     * @param y Y component.
     * @param z Z component.
     * @return The three values, locale formatted.
     */
    static QString tripleText(double x, double y, double z);

  private:
    QTreeWidget*          tree_{ nullptr };
    FactRow                selected_;
    FactRow                pose_;
    FactRow                size_;
    std::vector<RowInfo>  rows_;
    /// Set while the rows are being built or the readout is rewritten: a programmatic change is not a user's.
    bool                  rebuilding_{ false };
};









} // namespace robotstudio
