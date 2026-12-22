#include "TaskListPanel.hpp"

#include <algorithm>
#include <utility>

#include <QHeaderView>
#include <QFont>
#include <QLabel>
#include <QMetaObject>
#include <QProgressBar>
#include <QPushButton>
#include <QThread>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

#include <vine/appfw/ProgressHost.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/logging/Log.hpp>

using vn::appfw::ProgressHost;

namespace vn::app_shell
{

namespace
{

/**
 * @brief Converts a framework string (UTF-8) to the text a Qt widget takes.
 *
 * The shell's translation helper answers `vn::String`; Qt text is `QString`. One conversion here keeps every row text
 * going through the same encoding step instead of each call site inventing one.
 *
 * @param text Framework text.
 * @return The same text as a QString.
 */
QString toQString(const String& text)
{
    return QString::fromUtf8(reinterpret_cast<const char*>(text.data()), static_cast<int>(text.size()));
}

/// A row is indented by the tree's own nesting; this is the column layout of one row.
enum Column
{
    kTaskColumn,
    kStageColumn,
    kProgressColumn,
    kRoleColumn,
    kCancelColumn,
};

/**
 * @brief The text a task row shows for a host: the task title, else its stage, else a neutral placeholder.
 *
 * A host may be created with no title and no label (a fixture, an embedder that reports only a fraction), and an empty
 * cell would read as a rendering defect instead of "nothing was named".
 *
 * @param snapshot Host snapshot to name.
 * @return The row's task text.
 */
QString taskText(const ProgressHost::Snapshot& snapshot)
{
    if (!snapshot.title.empty()) {
        return toQString(snapshot.title);
    }
    if (!snapshot.label.empty()) {
        return toQString(snapshot.label);
    }
    return toQString(vn::appfw::translate("app_shell", "Unnamed task"));
}

/**
 * @brief The stage text of a row; empty while the host reports none, "Cancelling…" once a stop was requested.
 */
QString stageText(const ProgressHost::Snapshot& snapshot)
{
    if (snapshot.cancelSource.stop_requested()) {
        return toQString(vn::appfw::translate("app_shell", "Cancelling…"));
    }
    return toQString(snapshot.label);
}

/**
 * @brief The role of a row: where it sits in the foreground chain, or that it runs beside it.
 *
 * @param depth        Position in the foreground chain, or -1 for a background task.
 * @param drives_bar   Whether this host is the top of the foreground stack (the one the main bar draws).
 * @return The role text.
 */
QString roleText(int depth, bool drives_bar)
{
    if (depth < 0) {
        return toQString(vn::appfw::translate("app_shell", "Background"));
    }
    if (drives_bar) {
        return toQString(vn::appfw::translate("app_shell", "Foreground (bar)"));
    }
    return toQString(depth == 0 ? vn::appfw::translate("app_shell", "Foreground") : vn::appfw::translate("app_shell", "Nested"));
}

/**
 * @brief Draws a snapshot's progress into a row's bar.
 *
 * `position == 0` means "no progress reported yet" and is shown as an indeterminate bar - the same rule the status
 * bar uses, so the two cannot disagree about a task that has not started reporting.
 *
 * @param bar      Bar widget of the row.
 * @param snapshot Snapshot to draw.
 */
void drawProgress(QProgressBar& bar, const ProgressHost::Snapshot& snapshot)
{
    if (snapshot.position > 0.0) {
        bar.setRange(0, 1000);
        bar.setValue(static_cast<int>(snapshot.position * 1000.0));
        bar.setTextVisible(true);
    }
    else {
        bar.setRange(0, 0);
        bar.setTextVisible(false);
    }
}

} // namespace

VN_OBJECT_META_IMPL(TaskListPanel, vn::appfw::gui::Control)

TaskListPanel::TaskListPanel(QWidget* parent)
  : vn::appfw::gui::Control(new QWidget(parent))
{
    auto* root   = impl<QWidget>();
    auto* layout = new QVBoxLayout(root);
    layout->setContentsMargins(0, 0, 0, 0);

    tree_ = new QTreeWidget(root);
    tree_->setColumnCount(5);
    tree_->setRootIsDecorated(true);
    tree_->setUniformRowHeights(true);
    tree_->setAlternatingRowColors(true);
    tree_->setSelectionMode(QAbstractItemView::NoSelection);
    tree_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree_->header()->setSectionResizeMode(kTaskColumn, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(kStageColumn, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(kProgressColumn, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(kRoleColumn, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(kCancelColumn, QHeaderView::ResizeToContents);
    tree_->setHeaderLabels({ toQString(vn::appfw::translate("app_shell", "Task")),
                             toQString(vn::appfw::translate("app_shell", "Stage")),
                             toQString(vn::appfw::translate("app_shell", "Progress")),
                             toQString(vn::appfw::translate("app_shell", "Role")),
                             QString() });
    layout->addWidget(tree_);

    empty_hint_ = new QLabel(toQString(vn::appfw::translate("app_shell", "No tasks are running.")), root);
    empty_hint_->setAlignment(Qt::AlignCenter);
    layout->addWidget(empty_hint_);

    // The registry notifies from whichever thread changed it; the redraw is marshalled to the widget's thread.
    hosts_changed_ = ProgressHost::changed().connect([this] { requestRefresh(); });

    // Pick up operations that are already running instead of waiting for the next change.
    refresh();
}

TaskListPanel::~TaskListPanel()
{
    hosts_changed_.disconnect();
}

std::vector<std::uint64_t> TaskListPanel::rowIds() const
{
    std::vector<std::uint64_t> ids;
    ids.reserve(rows_.size());
    for (const Row& row : rows_) {
        ids.push_back(row.id);
    }
    return ids;
}

void TaskListPanel::requestRefresh()
{
    auto* root = impl<QWidget>();
    if (root == nullptr) {
        return;
    }

    if (QThread::currentThread() == root->thread()) {
        refresh();
        return;
    }

    // Posting to the widget rather than to the panel: Qt drops a queued call whose receiver is gone, and the widget is
    // destroyed with the panel, so the call can neither outlive the widgets nor run after this object died.
    QMetaObject::invokeMethod(root, [this] { refresh(); }, Qt::QueuedConnection);
}

void TaskListPanel::refresh()
{
    // ONE registry answer (the chain and every active host from the same instant): a row list built from two samples
    // could classify a host that registered between them as background while it already owns the bar.
    const ProgressHost::View view       = ProgressHost::currentView();
    const auto&              active     = view.active;
    const auto&              foreground = view.foreground;

    // Display order: the foreground chain first (stack order), then every host that is not part of it. A host that is
    // WAITING for the user (a prompt or a picker) is alive but not working, so it has no row while the wait lasts
    // (appfw-progress.md 2.6 / 2.7).
    std::vector<ProgressHost::Snapshot> ordered;
    ordered.reserve(active.size());
    std::vector<std::uint64_t> order_ids;
    order_ids.reserve(active.size());
    std::size_t chain_rows = 0;
    for (const auto& snapshot : foreground) {
        if (snapshot.waiting) {
            continue;
        }
        ordered.push_back(snapshot);
        order_ids.push_back(snapshot.id);
        ++chain_rows;
    }
    for (const auto& snapshot : active) {
        if (snapshot.waiting) {
            continue;
        }
        const bool in_chain = std::ranges::any_of(foreground, [&snapshot](const ProgressHost::Snapshot& chain) { return chain.id == snapshot.id; });
        if (!in_chain) {
            ordered.push_back(snapshot);
            order_ids.push_back(snapshot.id);
        }
    }

    // The row set and its order are what a rebuild is for; when they are unchanged, the cells are updated in place so a
    // percent step does not churn the widget tree.
    bool same_order = order_ids.size() == rows_.size();
    for (std::size_t index = 0; same_order && index < order_ids.size(); ++index) {
        same_order = rows_[index].id == order_ids[index];
    }
    if (!same_order) {
        rebuildRows(ordered, chain_rows);
    }

    // Fill the cells. `ordered` and `rows_` now have the same length and order. A percent step re-enters here about
    // once per percent, so a cell is written only when its text changed: setText re-polishes the item and re-emits its
    // changes, and a task row mostly reports the same three strings between stage boundaries.
    const std::size_t chain_size = chain_rows;
    for (std::size_t index = 0; index < ordered.size() && index < rows_.size(); ++index) {
        const ProgressHost::Snapshot& snapshot = ordered[index];
        Row&                          row      = rows_[index];
        const int                     depth    = index < chain_size ? static_cast<int>(index) : -1;
        const bool                    drives   = depth >= 0 && index + 1 == chain_size;

        const QString task_text = taskText(snapshot);
        if (row.item->text(kTaskColumn) != task_text) {
            row.item->setText(kTaskColumn, task_text);
        }
        const QString stage_text = stageText(snapshot);
        if (row.item->text(kStageColumn) != stage_text) {
            row.item->setText(kStageColumn, stage_text);
        }
        const QString role_text = roleText(depth, drives);
        if (row.item->text(kRoleColumn) != role_text) {
            row.item->setText(kRoleColumn, role_text);
        }

        if (row.item->font(kTaskColumn).bold() != drives) {
            QFont font = row.item->font(kTaskColumn);
            font.setBold(drives);
            row.item->setFont(kTaskColumn, font);
        }

        drawProgress(*row.bar, snapshot);

        // The cancel button holds the snapshot's shared stop state by value: it stays meaningful while the row is
        // shown, and a click after the host ended can only stop an operation that already stopped.
        if (row.cancel != nullptr) {
            row.cancel->setEnabled(!snapshot.cancelSource.stop_requested());
        }
    }

    empty_hint_->setVisible(rows_.empty());
    tree_->setVisible(!rows_.empty());
}

void TaskListPanel::rebuildRows(const std::vector<ProgressHost::Snapshot>& ordered, std::size_t chain_size)
{
    tree_->clear();
    rows_.clear();
    rows_.reserve(ordered.size());

    // The chain nests through the tree itself (a child row under its parent), so the indentation and the expand arrows
    // are Qt's, not a padding string the next font or style would misalign. `chain_size` comes from the same view the
    // order was built from, so the nesting and the order cannot describe two different registries.
    QTreeWidgetItem* parent = nullptr;

    for (std::size_t index = 0; index < ordered.size(); ++index) {
        auto* item = parent != nullptr && index < chain_size ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
        if (index < chain_size) {
            parent = item;
        }

        auto* bar = new QProgressBar(tree_);
        bar->setTextVisible(false);
        bar->setMinimumWidth(120);
        tree_->setItemWidget(item, kProgressColumn, bar);

        auto* cancel = new QPushButton(toQString(vn::appfw::translate("app_shell", "Cancel operation")), tree_);
        cancel->setFlat(true);
        tree_->setItemWidget(item, kCancelColumn, cancel);

        // Captured by value: the source is shared stop state, so the click stays safe after the snapshot is gone.
        // The copy is non-const and the lambda is mutable, because a capture copies the variable's type including
        // its constness, and request_stop() is a non-const member.
        std::stop_source source = ordered[index].cancelSource;
        QObject::connect(cancel, &QPushButton::clicked, tree_, [this, root = tree_, source]() mutable {
            if (source.stop_requested()) {
                return; // Already asked; the row will disappear when the operation unwinds.
            }
            source.request_stop();

            // Redraw on the next event-loop turn, never from inside the click: the refresh may delete this row's own
            // button, and a sender must not be destroyed while its signal is being delivered. The stop state is
            // shared, so every row of the chain - not only the clicked one - redraws as "cancel requested".
            QMetaObject::invokeMethod(root, [this] { refresh(); }, Qt::QueuedConnection);
        });

        rows_.push_back(Row{ ordered[index].id, item, bar, cancel });
    }

    tree_->expandAll();
}

} // namespace vn::app_shell
