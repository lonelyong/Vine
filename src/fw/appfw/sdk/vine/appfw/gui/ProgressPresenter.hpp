#pragma once

#include "Control.hpp"

class QWidget;

VN_APPFWGUI_NS_BEGIN

/**
 * @brief Automatic main-thread progress bar.
 *
 * Subscribes to vn::appfw::ProgressHost::changed() and renders the top of the foreground stack
 * (the innermost long-running command) in a compact bar with a cancel button; when nested commands
 * push deeper, a breadcrumb ("parent > child") is shown; concurrent background hosts (outside the
 * foreground chain) are summarized by a small badge. The native widget is hidden by default,
 * appears automatically once an operation has been running past a short threshold, and hides
 * shortly after all operations end, so operations do not need to write any presentation code. A
 * foreground operation that reports no progress is shown as an indeterminate (busy) bar; the
 * cancel button stops the foreground operation. After a stop request the cancel control is
 * disabled and the message reads "Cancelling…" until the host unwinds (stage in the tooltip);
 * a host waiting for the user is absent from the registry's presentation reads, so its bar and
 * the cancel control hide and the show delay restarts when work resumes.
 *
 * Nothing is polled: a change in the registry redraws the bar, and the two delays (appearing and
 * hiding) are the only timer the presenter arms - an idle window holds none at all. The
 * notification may arrive on any thread, because operations report from wherever they run, and is
 * marshalled to the application thread before a widget is touched.
 *
 * The cluster reads as one line of the status bar: a slim square-cornered progress track with a fixed-width percentage readout beside
 * it, a flat close-glyph cancel control, a compact icon-and-count background badge, and the stage message last (the
 * breadcrumb while a nested chain is deeper than one). The percentage cell is reserved even while indeterminate, so
 * only the stage message changes width and no control moves under the pointer when a stage name changes. A host that
 * has not reported progress (`position == 0`) is drawn as an indeterminate track with an empty percentage cell - the
 * same rule the task list uses. The glyphs follow the palette's text colour across light and dark themes.
 *
 * The framework installs it as the content of the left-side `appfw.statusbar.progress` status item (role `Activity`,
 * provider `appfw`); the item container owns the presenter's native widget while added, and the presenter wrapper
 * stays caller-owned (see appfw-status-bar.md F2).
 */
class VN_APPFW_API ProgressPresenter : public Control {
    VN_OBJECT_META_DECL

  public:
    explicit ProgressPresenter(QWidget* parent = nullptr);
    ~ProgressPresenter() override;

    /**
     * @brief Returns whether any progress-host-backed operation is running.
     *
     * @details
     * - This is the presenter's engagement, not the busy gate: a background task keeps it true while the foreground
     *   bar is empty. `Application::isBusy()` is the other question - whether a foreground host (the boot door or a
     *   task that owns the bar) exists.
     *
     * @return true while at least one host is active, foreground or background.
     */
    bool isBusy() const;

  public:
    /**
     * @brief Fired when the user clicks the background badge.
     *
     * @details
     * - The badge says "some operations are running beside the one on the bar"; the list that names them is a
     *   presentation the SHELL owns, so the presenter only reports the click and names no command: a host connects
     *   this to whatever opens its task list (`show_tasks` in app_shell), and appfw keeps no knowledge of a shell
     *   command (`G2`).
     * - Fired on the application thread, from the widget's click handler.
     */
    Event<ProgressPresenter, EventArgs> tasks_requested;

  private:
    /**
     * @brief Redraws the bar from the registry; application thread only.
     */
    void refresh();

    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
