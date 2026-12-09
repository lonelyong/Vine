#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPoint>
#include <QString>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>

#include <robotstudio/kit/Chain.hpp>

#include "PanelBase.hpp"
#include "SceneRenderView.hpp"
#include "SceneBuild.hpp"

namespace robotstudio
{

/**
 * @brief `robotstudio.dock.structure`: the current scene's object tree as rows, with per-object visibility and a selection marker.
 *
 * @details
 * - THE TREE IS A SCENE'S (2.10, `F5`): its root row is the workcell's world frame, every object hangs under the object
 *   that owns the frame it is mounted on (a top-level object under the world row), and a device row expands to the
 *   link/joint chain it is built from. A device document owns no workcell and therefore no object tree, so the panel
 *   states that instead of listing a definition the link list already shows.
 * - NOTHING IS CACHED: every content change clears and rebuilds the rows, which is what keeps a removed object from
 *   leaving a row behind (`P6`).
 * - THE PANEL OWNS NO STATE: the check box writes `SceneRenderView::setObjectVisible` and the row click calls
 *   `selectObject`; both live in the view, so the document stays clean and a rebuild of the picture keeps them (`2.9`).
 * - A SELECTION IS FOLLOWED BOTH WAYS: picking in the picture selects the row (and the link row when a leaf was picked),
 *   and clicking a row selects in the picture. `onViewStateChanged()` only moves the selection marker - it never
 *   rebuilds rows, so the user's expanded branches survive.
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

    /// The row's kind column ("World", "Device", "Rigid object", "Coordinate", "Link", or the joint type).
    QString rowKind(int row) const
    {
        const QTreeWidgetItem* item = itemAt(row);
        return item != nullptr ? item->text(1) : QString();
    }

    /// Whether the row's check box is on; the world and link/joint rows are never checkable and answer false.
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

    /// The sentence shown instead of the tree; empty while the panel shows rows.
    QString messageText() const
    {
        return message_->isHidden() ? QString() : message_->text();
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
     * @param parent   The parent row: the world row for an object mounted on it, else the owning object's row.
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

    /// Moves the selection marker to the view's selection.
    void syncSelection();

    /// Shows one sentence instead of the tree: no document, or a document that is not a scene.
    void showMessage(const vn::String& sentence);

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
     * @brief The world row's name: the root frame's own name, or the product's word for it when the frame states none.
     *
     * @param root The scene's root frame.
     * @return The frame's name, or the translated word.
     */
    static QString rootText(const vn::robotics::kinematics::Frame& root);

    /**
     * @brief The kind column of one scene object.
     *
     * @param object The object to name.
     * @return The translated kind.
     */
    static QString objectKindText(const vn::robotics::workcell::SceneObject& object);

  private:
    QLabel*               message_{ nullptr };
    QTreeWidget*          tree_{ nullptr };
    std::vector<RowInfo>  rows_;
    /// Set while the rows are being built: a programmatic change is not a user's.
    bool                  rebuilding_{ false };
};









} // namespace robotstudio
