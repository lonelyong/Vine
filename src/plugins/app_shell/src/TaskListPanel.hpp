#pragma once

#include <cstdint>
#include <vector>

#include <QObject>

#include <vine/Signal.hpp>
#include <vine/appfw/ProgressHost.hpp>
#include <vine/appfw/gui/Control.hpp>

class QLabel;
class QProgressBar;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace vn::app_shell
{

/**
 * @brief The running-tasks list: every live progress host as one row.
 *
 * @details
 * - This is the exact view of what is running (`appfw-progress.md` 2.6): a row exists exactly while its host is
 *   registered, because the panel owns no task state of its own - it redraws from `ProgressHost`'s value snapshots
 *   whenever the registry changes. The status bar's bar and this list therefore cannot disagree about which tasks
 *   exist; they only differ in their time constants (the bar delays, the list does not).
 * - The foreground chain comes first, in stack order and indented, the innermost row marked as the one that drives
 *   the main bar; background tasks follow it. Each row carries the task title (what the operation is), the stage label
 *   (where it is), its progress (or a busy bar while `position == 0`, the same rule the main bar uses), its role and a
 *   cancel button.
 * - Cancelling a row requests a stop on that host's source. Nested foreground rows share their chain's source, so a
 *   cancel stops the whole operation rather than one nesting level - the same thing the status bar's cancel does.
 *
 * @note The panel is a PRESENTER: it reads `ProgressHost` and draws. It does not decide what a task is, does not keep
 *       a history (a finished task's row simply disappears; `../backlog/appfw-progress.md` P1) and does not own the
 *       operations it lists.
 */
class TaskListPanel final : public vn::appfw::gui::Control {
    VN_OBJECT_META_DECL

  public:
    explicit TaskListPanel(QWidget* parent = nullptr);
    ~TaskListPanel() override;

    /**
     * @brief Returns the ids of the rows currently shown, in display order.
     *
     * @note For tests and for the shell's diagnostics; the ids are the host identities `ProgressHost::Snapshot::id`
     *       reports, never pointers.
     *
     * @return One host id per row, foreground chain first.
     */
    std::vector<std::uint64_t> rowIds() const;

  private:
    /**
     * @brief Redraws the list from the registry; application thread only.
     */
    void refresh();

    /**
     * @brief Asks for a redraw on the application thread, from whichever thread reported the change.
     */
    void requestRefresh();

    /**
     * @brief Schedules one `layoutColumns` pass on the next event-loop turn; repeated requests coalesce.
     */
    void scheduleColumnLayout();

    /**
     * @brief Shares the width left by the content-sized columns between the task and stage columns.
     *
     * @details
     * - `QHeaderView` has no weighted stretch (its Stretch sections split evenly), so the task and stage columns are
     *   Fixed and this method assigns them the leftover width in the `kTaskColumnWeight : kStageColumnWeight` ratio.
     * - Both flexible columns share a minimum width (`kFlexibleColumnMinWidthPx`); when the panel is too narrow for
     *   both, they stop at that minimum and the wider header makes the tree scroll horizontally rather than squeezing
     *   the columns unreadable.
     * - It runs on the next event-loop turn, after the header has recomputed the content-sized columns.
     */
    void layoutColumns();

    /**
     * @brief One live row and the widgets it owns.
     */
    struct Row {
        std::uint64_t    id{ 0 };            ///< Host identity the row belongs to.
        QTreeWidgetItem* item{ nullptr };    ///< Tree item; owned by the tree.
        QProgressBar*    bar{ nullptr };     ///< Progress track cell widget; owned by the tree (the cell widget).
        QLabel*          percent{ nullptr }; ///< Percentage readout beside the track; owned by the tree.
        QPushButton*     cancel{ nullptr };  ///< Cancel glyph cell widget; owned by the tree (the cell widget).
    };

    /**
     * @brief Rebuilds the rows in the order the given snapshots are in, because the chain changed shape.
     *
     * @param ordered    Snapshots in display order: the foreground chain first (stack order), then background hosts.
     * @param chain_size How many leading rows are the foreground chain; from the same view `ordered` was built from.
     */
    void rebuildRows(const std::vector<vn::appfw::ProgressHost::Snapshot>& ordered, std::size_t chain_size);

    QTreeWidget* tree_       = nullptr;
    QLabel*      empty_hint_ = nullptr;

    /// Whether a scheduled column layout pass is pending; coalesces a burst of header resizes into one pass.
    bool column_layout_scheduled_{ false };

    /// Rows in display order; the ids are what tells "the same row" from "a new one" across a refresh.
    std::vector<Row> rows_;

    /// Connection to ProgressHost::changed(); cancelled with the panel.
    vn::Connection hosts_changed_;
};

} // namespace vn::app_shell
