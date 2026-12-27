#pragma once

#include <QGuiApplication>
#include <QRect>
#include <QScreen>
#include <QSize>
#include <QSizePolicy>
#include <QWidget>

/**
 * @brief Geometry rules for panes: extent ownership, page binding and floating constraints.
 *
 * A pane's extent belongs to the dock layout (default/minimum size hints and splitter cells), never to the content page;
 * a floating pane can be created from three drag sources (title bar, tab strip, flyout) plus the public API, so the
 * floor and the title-bar reach rule live here instead of being repeated per call site.
 */
namespace DockingPaneGeometry
{

/// Preferred extent of a docked pane; content never proposes a different one.
constexpr int defaultWidth  = 200;
/// Preferred extent of a docked pane; content never proposes a different one.
constexpr int defaultHeight = 200;
/// Floor for a pane: a docked splitter cell and a floating window both stop here.
constexpr int minimumWidth  = 120;
/// Floor for a pane: a docked splitter cell and a floating window both stop here.
constexpr int minimumHeight = 80;
/// How much of the title bar must stay inside the screen for the pane to be grabbable.
constexpr int titleBarMargin = 24;

/**
 * @brief Preferred extent of a pane container, independent of its content.
 * @return The default pane size.
 */
inline QSize defaultPaneSize()
{
    return QSize(defaultWidth, defaultHeight);
}

/**
 * @brief Minimum extent of a pane container, independent of its content.
 * @return The minimum pane size.
 */
inline QSize minimumPaneSize()
{
    return QSize(minimumWidth, minimumHeight);
}

/**
 * @brief Makes a widget a pane's page: the pane owns the extent, the page never proposes one.
 *
 * @details
 * - A pane container's size hints are its layout's, not its client's. `QSizePolicy::Ignored` on both axes makes the
 *   pane's content layout and a tab group's stack ignore the page's `sizeHint()` / `minimumSizeHint()`, so text,
 *   tree expansion or selection changes cannot move the splitter. A later policy change on the page cannot take the
 *   proposal back: the pane container itself also answers a fixed `sizeHint()` / `minimumSizeHint()`.
 * - An explicit minimum size the page sets is also not a pane extent; the page clips or scrolls inside the cell the
 *   dock layout gave it instead of pushing the cell wider.
 *
 * @param page Page widget to bind; nullptr is ignored.
 */
inline void makePanePage(QWidget* page)
{
    if (page == nullptr) {
        return;
    }
    page->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
}

/**
 * @brief Floors the size of a floating pane.
 *
 * @param pane Pane to constrain.
 */
inline void applyFloatingMinimum(QWidget* pane)
{
    pane->setMinimumSize(qMax(pane->minimumWidth(), minimumWidth), qMax(pane->minimumHeight(), minimumHeight));
}

/**
 * @brief Drops the floating floor, so a docked pane follows its splitter again.
 *
 * @param pane Pane to release.
 */
inline void clearFloatingMinimum(QWidget* pane)
{
    pane->setMinimumSize(0, 0);
}

/**
 * @brief Moves a floating pane so its title bar stays reachable.
 *
 * A fast drag can drop the pane outside the screen, where its title bar cannot be
 * grabbed any more (and the pane is then unrecoverable). This pulls it back so at
 * least titleBarMargin pixels of the title bar remain inside the available area.
 *
 * @param pane        Floating pane to constrain.
 *                    A docked pane is a child widget, not a window: its frameGeometry() is
 *                    parent-relative while the screen rect is global, so moving it here would
 *                    push it out of its splitter cell (the pane disappears while its cell keeps
 *                    its space, until the next layout pass puts it back). Such a pane is left
 *                    untouched and false is returned.
 * @param titleHeight Height of the pane's title bar.
 * @return true when the pane had to be moved.
 */
inline bool keepTitleBarReachable(QWidget* pane, int titleHeight)
{
    if (pane == nullptr || !pane->isWindow()) {
        return false;
    }

    QScreen* screen = pane->screen();
    if (screen == nullptr) {
        return false;
    }

    const QRect  available = screen->availableGeometry();
    const QRect  frame     = pane->frameGeometry();
    const QPoint before    = frame.topLeft();

    // Horizontally the pane may hang off the screen as long as the margin is visible;
    // vertically the title bar has to stay inside.
    const int min_x = available.left() - frame.width() + titleBarMargin;
    const int max_x = available.right() - titleBarMargin;
    const int max_y = available.bottom() - qMax(titleBarMargin, titleHeight);

    QPoint pos(before);
    pos.setX(qBound(qMin(min_x, max_x), pos.x(), qMax(min_x, max_x)));
    pos.setY(qBound(available.top(), pos.y(), qMax(available.top(), max_y)));

    if (pos == before) {
        return false;
    }

    pane->move(pos);
    return true;
}

} // namespace DockingPaneGeometry
