#include "TaskListPanel.hpp"

#include <algorithm>
#include <utility>

#include <QColor>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QMetaObject>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QPointF>
#include <QPen>
#include <QProgressBar>
#include <QPushButton>
#include <QThread>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>
#include <QtGlobal>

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

/// Fixed action column holding one compact glyph button, with a little breathing room around it.
constexpr int kCancelColumnWidthPx = 36;
/// Weights of the two flexible columns: the width left by the content-sized columns is split Task : Stage in this
/// ratio.
constexpr int kTaskColumnWeight = 2;
constexpr int kStageColumnWeight = 1;
/// Minimum width of each flexible column; once both no longer fit, the header turns wider than the viewport and the
/// tree shows its horizontal scrollbar instead of squeezing them further.
constexpr int kFlexibleColumnMinWidthPx = 60;
/// Square glyph button inside a row, matching the status bar's cancel control.
constexpr int kCancelButtonSizePx = 20;
/// Row height with breathing room around the compact cell widgets, so neither stretches to the cell's edge.
constexpr int kRowHeightPx = 26;
/// Slim progress track; the percentage is a fixed-width readout beside it like the status bar's cluster.
constexpr int kProgressBarHeightPx = 10;
constexpr int kProgressBarMinWidthPx = 120;
/// Horizontal inset between a progress cell's edge and its track/readout.
constexpr int kProgressCellPaddingPx = 6;

/**
 * @brief Paints the close glyph in the palette's text colours so it stays legible across light and dark themes.
 *
 * The same glyph as the status bar's cancel control: an icon instead of a text label keeps the action column narrow,
 * while the translated tooltip and accessible name still spell out the action.
 *
 * @param palette Palette whose normal and disabled text colours draw the icon modes.
 * @return The icon; never null.
 */
QIcon makeCloseIcon(const QPalette& palette)
{
    constexpr int kGlyphCanvasPx = 64;

    auto render = [](const QColor& color) {
        QPixmap pixmap(kGlyphCanvasPx, kGlyphCanvasPx);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(color, 7.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawLine(QPointF(19, 19), QPointF(45, 45));
        painter.drawLine(QPointF(45, 19), QPointF(19, 45));
        return pixmap;
    };

    QIcon icon;
    icon.addPixmap(render(palette.color(QPalette::WindowText)), QIcon::Normal, QIcon::Off);
    icon.addPixmap(render(palette.color(QPalette::Disabled, QPalette::WindowText)), QIcon::Disabled, QIcon::Off);
    return icon;
}

/**
 * @brief Flat cancel button whose close glyph follows the palette (light/dark switches re-tint it).
 */
class CancelButton final : public QPushButton {
  public:
    explicit CancelButton(QWidget* parent)
      : QPushButton(parent)
    {
        setFlat(true);
        setCursor(Qt::PointingHandCursor);
        setIconSize(QSize(13, 13));
        setFixedSize(kCancelButtonSizePx, kCancelButtonSizePx);
        refreshIcon();
    }

  protected:
    void changeEvent(QEvent* event) override
    {
        QPushButton::changeEvent(event);
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
            refreshIcon();
        }
    }

  private:
    void refreshIcon()
    {
        setIcon(makeCloseIcon(palette()));
    }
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
 * @brief Draws a snapshot's progress into a row's track and percentage readout.
 *
 * `position == 0` means "no progress reported yet" and is shown as an indeterminate track - the same rule the status
 * bar uses, so the two cannot disagree about a task that has not started reporting.
 *
 * @param bar      Progress track of the row.
 * @param percent  Fixed-width percentage readout beside the track.
 * @param snapshot Snapshot to draw.
 */
void drawProgress(QProgressBar& bar, QLabel& percent, const ProgressHost::Snapshot& snapshot)
{
    if (snapshot.position > 0.0) {
        const int value = qBound(0, static_cast<int>(snapshot.position * 1000.0), 1000);
        bar.setRange(0, 1000);
        bar.setValue(value);
        percent.setText(QStringLiteral("%1%").arg(qRound(value / 10.0)));
    }
    else {
        bar.setRange(0, 0);
        bar.setValue(0);
        percent.clear();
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

    // Palette-driven flat chrome matching the status bar's progress cluster: slim track, fixed-width percentage
    // readout, borderless cancel glyph. Neutral translucent greys read on light and dark themes.
    tree_->setStyleSheet(QStringLiteral(
      "QProgressBar#taskProgress { border: 1px solid rgba(127, 127, 127, 70); border-radius: 0px;"
      " background-color: rgba(127, 127, 127, 28); }"
      "QProgressBar#taskProgress::chunk { border-radius: 0px; background-color: palette(highlight); }"
      "QLabel#taskPercent { color: palette(window-text); }"
      "QPushButton#taskCancel { border: none; border-radius: 4px; padding: 0; background-color: transparent; }"
      "QPushButton#taskCancel:hover { background-color: rgba(127, 127, 127, 40); }"
      "QPushButton#taskCancel:pressed { background-color: rgba(127, 127, 127, 70); }"
      "QPushButton#taskCancel:disabled { background-color: transparent; }"));

    // Task and Stage share the width the content-sized columns leave: QHeaderView has no weighted stretch (its
    // Stretch sections split evenly), so both are Fixed and layoutColumns() assigns them the leftover in the
    // configured weights whenever the header geometry or a content-sized column changes.
    QHeaderView* header = tree_->header();
    header->setStretchLastSection(false);
    header->setHighlightSections(false);
    header->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    header->setSectionResizeMode(kTaskColumn, QHeaderView::Fixed);
    header->setSectionResizeMode(kStageColumn, QHeaderView::Fixed);
    header->setSectionResizeMode(kProgressColumn, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(kRoleColumn, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(kCancelColumn, QHeaderView::Fixed);
    header->resizeSection(kCancelColumn, kCancelColumnWidthPx);

    // Both triggers fire after QHeaderView has recomputed the content-sized columns; the rebalance runs on the next
    // event-loop turn, never inside that resize pass.
    QObject::connect(header, &QHeaderView::geometriesChanged, root, [this] { scheduleColumnLayout(); });
    QObject::connect(header, &QHeaderView::sectionResized, root, [this](int logical_index, int, int) {
        if (logical_index != kTaskColumn && logical_index != kStageColumn) {
            scheduleColumnLayout();
        }
    });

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

void TaskListPanel::scheduleColumnLayout()
{
    if (column_layout_scheduled_) {
        return;
    }
    auto* root = impl<QWidget>();
    if (root == nullptr) {
        return;
    }
    column_layout_scheduled_ = true;
    QMetaObject::invokeMethod(root, [this] {
        column_layout_scheduled_ = false;
        layoutColumns();
    }, Qt::QueuedConnection);
}

void TaskListPanel::layoutColumns()
{
    QHeaderView* header     = tree_->header();
    const int    view_width = header->viewport()->width();
    if (view_width <= 0) {
        return;
    }

    // The content-sized and fixed columns count first; whatever they leave is shared by the two flexible columns.
    int content_width = 0;
    for (int column = 0; column < header->count(); ++column) {
        if (column != kTaskColumn && column != kStageColumn) {
            content_width += header->sectionSize(column);
        }
    }

    const int section_min = header->minimumSectionSize();
    const int column_min  = qMax(kFlexibleColumnMinWidthPx, section_min);
    const int available   = view_width - content_width;

    int task_width  = column_min;
    int stage_width = column_min;
    if (available >= 2 * column_min) {
        const int total_weight = kTaskColumnWeight + kStageColumnWeight;
        task_width             = qMax(column_min, available * kTaskColumnWeight / total_weight);
        stage_width            = available - task_width;
        if (stage_width < column_min) {
            stage_width = column_min;
            task_width  = available - column_min;
        }
    }
    // Otherwise both columns stop at their minimum; the header becomes wider than the viewport, so the tree's
    // horizontal scrollbar appears rather than the columns squeezing below a readable width.
    header->resizeSection(kTaskColumn, task_width);
    header->resizeSection(kStageColumn, stage_width);
}

void TaskListPanel::refresh()
{
    // ONE registry answer (the chain and every active host from the same instant): a row list built from two samples
    // could classify a host that registered between them as background while it already owns the bar.
    const ProgressHost::View view       = ProgressHost::currentView();
    const auto&              active     = view.active;
    const auto&              foreground = view.foreground;

    // Display order: the foreground chain first (stack order), then every host that is not part of it. The view is
    // already the presentation view: a host waiting for the user (and the chain it blocks) is absent from both lists.
    std::vector<ProgressHost::Snapshot> ordered;
    ordered.reserve(active.size());
    std::vector<std::uint64_t> order_ids;
    order_ids.reserve(active.size());
    for (const auto& snapshot : foreground) {
        ordered.push_back(snapshot);
        order_ids.push_back(snapshot.id);
    }
    for (const auto& snapshot : active) {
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
        rebuildRows(ordered, foreground.size());
    }

    // Fill the cells. `ordered` and `rows_` now have the same length and order. A percent step re-enters here about
    // once per percent, so a cell is written only when its text changed: setText re-polishes the item and re-emits its
    // changes, and a task row mostly reports the same three strings between stage boundaries.
    const std::size_t chain_size = foreground.size();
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

        drawProgress(*row.bar, *row.percent, snapshot);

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

    const int     percent_width = QFontMetrics(tree_->font()).horizontalAdvance(QStringLiteral("100%")) + 2;
    const QString cancel_action = toQString(vn::appfw::translate("app_shell", "Cancel operation"));

    for (std::size_t index = 0; index < ordered.size(); ++index) {
        auto* item = parent != nullptr && index < chain_size ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree_);
        item->setSizeHint(kTaskColumn, QSize(0, kRowHeightPx));
        if (index < chain_size) {
            parent = item;
        }

        // Cell widgets are stretched to the cell's rectangle by the view, so each sits inside a container that centres
        // or pads it: otherwise the slim track and the compact cancel glyph would paint edge to edge at full height.
        auto* progress_cell   = new QWidget(tree_);
        auto* progress_layout = new QHBoxLayout(progress_cell);
        progress_layout->setContentsMargins(kProgressCellPaddingPx, 0, kProgressCellPaddingPx, 0);
        progress_layout->setSpacing(6);

        auto* bar = new QProgressBar(progress_cell);
        bar->setObjectName(QStringLiteral("taskProgress"));
        bar->setTextVisible(false);
        bar->setMinimumWidth(kProgressBarMinWidthPx);
        bar->setFixedHeight(kProgressBarHeightPx);
        progress_layout->addWidget(bar, 1, Qt::AlignVCenter);

        auto* percent = new QLabel(progress_cell);
        percent->setObjectName(QStringLiteral("taskPercent"));
        percent->setAlignment(Qt::AlignVCenter | Qt::AlignRight);
        percent->setTextFormat(Qt::PlainText);
        percent->setFixedWidth(percent_width);
        progress_layout->addWidget(percent, 0, Qt::AlignVCenter);
        tree_->setItemWidget(item, kProgressColumn, progress_cell);

        auto* cancel_cell   = new QWidget(tree_);
        auto* cancel_layout = new QHBoxLayout(cancel_cell);
        cancel_layout->setContentsMargins(0, 0, 0, 0);
        cancel_layout->setSpacing(0);

        auto* cancel = new CancelButton(cancel_cell);
        cancel->setObjectName(QStringLiteral("taskCancel"));
        cancel->setToolTip(cancel_action);
        cancel->setAccessibleName(cancel_action);
        cancel_layout->addWidget(cancel, 0, Qt::AlignCenter);
        tree_->setItemWidget(item, kCancelColumn, cancel_cell);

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

        rows_.push_back(Row{ ordered[index].id, item, bar, percent, cancel });
    }

    tree_->expandAll();
}

} // namespace vn::app_shell
