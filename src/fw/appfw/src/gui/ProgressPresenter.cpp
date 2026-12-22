#include <vine/appfw/gui/ProgressPresenter.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <vector>

#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QThread>
#include <QTimer>

#include <vine/Signal.hpp>

#include "ControlData.hpp"
#include "Convert.hpp"
#include "GuiText.hpp"
#include <vine/appfw/ProgressHost.hpp>

VN_APPFWGUI_NS_BEGIN

namespace
{

/// How long an operation runs before the bar appears.
constexpr int kShowDelayMs = 400;

/// How long the bar stays visible after the operation ends.
constexpr int kHideDelayMs = 300;

/// Widest the stage message draws before it is elided; the message is the cluster's only flexible element.
constexpr int kStageTextWidthPx = 260;

/**
 * @brief The words for ONE host on the bar's line: its stage, else the task it was created as, else an ellipsis.
 *
 * @details
 * - One rule, applied to every host: the label is what the host is doing now, the title is what the host is (the
 *   command manager sets it from the command's description), and a host that has neither shows an ellipsis rather
 *   than an empty gap. The single-host line and every breadcrumb segment therefore name a host the same way.
 *
 * @param host Snapshot of one foreground host.
 * @return The host's words.
 */
QString hostText(const vn::appfw::ProgressHost::Snapshot& host)
{
    if (!host.label.empty()) {
        return Convert::toQString(host.label);
    }
    if (!host.title.empty()) {
        return Convert::toQString(host.title);
    }
    return QStringLiteral("\u2026");
}

/**
 * @brief The one line that names what the foreground stack is doing now.
 *
 * A nested chain reads as a breadcrumb ("parent \u25B8 child"); a single host reads as its live stage. Every segment
 * goes through hostText(), so a nested child that reports progress before naming its stage still appears by its title
 * instead of as a blank segment.
 *
 * @param chain Foreground snapshots, outermost first.
 * @return The stage text; empty when nothing is running.
 */
QString stageText(const std::vector<vn::appfw::ProgressHost::Snapshot>& chain)
{
    if (chain.empty()) {
        return {};
    }

    if (chain.size() == 1) {
        return hostText(chain.front());
    }

    QString text;
    for (const auto& host : chain) {
        if (!text.isEmpty()) {
            text += QStringLiteral(" \u25B8 ");
        }
        text += hostText(host);
    }
    return text;
}

} // namespace

VN_OBJECT_META_IMPL(ProgressPresenter, Control)

struct ProgressPresenter::Impl : public ControlData {
    /// Owning presenter, redrawn from the change handler.
    ProgressPresenter* self = nullptr;

    QProgressBar* bar              = nullptr;
    QLabel*       stage_label     = nullptr;
    QPushButton*  background_button = nullptr;
    QPushButton*  cancel           = nullptr;
    QTimer*       timer            = nullptr;

    /// Connection to ProgressHost::changed(); held so it is cancelled with the presenter.
    vn::Connection hosts_changed{};

    /// Identity of the tracked foreground host (drives the main bar), 0 when none.
    ///
    /// The host may be destroyed on the thread that ran the command while this presenter keeps drawing on
    /// the application thread, so the presenter keeps the identity a snapshot reported and never a pointer.
    std::uint64_t    foreground_id = 0;
    /// Cancellation state of that host: standard shared stop state, valid after the host is gone.
    std::stop_source foreground_cancel{};
    /// Whether the foreground chain had an owner on the previous refresh; the show delay starts on the false->true edge.
    bool had_foreground = false;
    std::chrono::steady_clock::time_point host_seen_at{};
    std::chrono::steady_clock::time_point hide_at{};
    bool                                  bar_visible  = false;
    bool                                  hide_pending = false;

    /**
     * @brief Redraws on every progress state change, whichever thread reported it.
     *
     * The registry is written by the operation, which reports from whatever thread it runs on,
     * while the widgets may only be touched on the application thread. Notifications that arrive
     * on the application thread redraw inline - that is the common case, and going through the
     * event loop would only delay it - and the rest are posted to the native widget. Posting to
     * the widget (rather than to the application) is what makes the posted call safe: Qt drops a
     * queued call whose receiver has been destroyed, and this presenter is destroyed with its
     * widget, so the call can neither outlive the widgets nor run after `self` is gone.
     *
     * @param data State to redraw.
     */
    static void onHostsChanged(Impl* data)
    {
        auto* const root = static_cast<QWidget*>(data->impl);
        if (root == nullptr) {
            return;
        }

        if (QThread::currentThread() == root->thread()) {
            data->self->refresh();
            return;
        }

        QMetaObject::invokeMethod(root, [data] { data->self->refresh(); }, Qt::QueuedConnection);
    }
};

ProgressPresenter::ProgressPresenter(QWidget* parent)
  : Control(new Impl(), new QWidget(parent))
{
    auto* data = dptr();
    auto* root = impl<QWidget>();
    data->self = this;

    auto* layout = new QHBoxLayout(root);
    layout->setContentsMargins(6, 0, 6, 0);
    layout->setSpacing(6);

    // The cluster is flat and palette-driven so it reads as one line of the status bar, not as a dialog row: a thin
    // track with a highlight chunk, hairline colours that survive a light/dark switch, and borderless buttons.
    root->setStyleSheet(
        QStringLiteral("QProgressBar { border: 1px solid rgba(127, 127, 127, 70); border-radius: 5px;"
                       " background: rgba(127, 127, 127, 30); text-align: center; }"
                       "QProgressBar::chunk { border-radius: 4px; background-color: palette(highlight); }"
                       "QPushButton { border: none; padding: 0px 4px; }"
                       "QPushButton:hover { background-color: rgba(127, 127, 127, 40); border-radius: 4px; }")
        );

    // THE CONTROLS COME FIRST AND THE MESSAGE LAST: bar, cancel, badge are fixed-width, so the only element whose size
    // changes - the stage text - sits after all of them and nothing moves when it does. A message in the middle pushed
    // the cancel button right and left on every stage change; a control must not move under the pointer. The bar's own
    // text is the percentage alone, so the message is never repeated inside it.
    data->bar = new QProgressBar(root);
    data->bar->setObjectName(QStringLiteral("progressBar"));
    data->bar->setRange(0, 1000);
    data->bar->setFixedWidth(110);
    data->bar->setFixedHeight(16);
    data->bar->setTextVisible(false);
    layout->addWidget(data->bar);

    // A flat "×" with the translated tooltip instead of a text button: it is the same glyph the tab strip and the
    // config window use for their close affordances, it is language-neutral (the English "Cancel operation" was the
    // longest text in the cluster) and it keeps the control a fixed, small width. The tooltip and the accessible name
    // spell the action the way the task list does: it cancels the operation (the whole chain), not one stage.
    data->cancel = new QPushButton(QStringLiteral("×"), root);
    data->cancel->setObjectName(QStringLiteral("progressCancel"));
    data->cancel->setToolTip(translate("appfw", "Cancel operation"));
    data->cancel->setAccessibleName(translate("appfw", "Cancel operation"));
    data->cancel->setFlat(true);
    data->cancel->setCursor(Qt::PointingHandCursor);
    data->cancel->setFixedSize(20, 18);
    QFont glyph = data->cancel->font();
    glyph.setPointSizeF(glyph.pointSizeF() + 1.5);
    data->cancel->setFont(glyph);
    layout->addWidget(data->cancel);

    data->background_button = new QPushButton(root);
    data->background_button->setObjectName(QStringLiteral("progressBackground"));
    data->background_button->setVisible(false);
    // A badge, not a command button: flat, frameless, and it only SAYS how many operations run beside the bar.
    // Clicking it asks the shell for the list that names them (tasks_requested), which is why it is a button at all.
    data->background_button->setFlat(true);
    data->background_button->setCursor(Qt::PointingHandCursor);
    layout->addWidget(data->background_button);

    data->stage_label = new QLabel(root);
    data->stage_label->setObjectName(QStringLiteral("progressLabel"));
    data->stage_label->setMaximumWidth(kStageTextWidthPx);
    data->stage_label->setVisible(false);
    layout->addWidget(data->stage_label);

    // The wrapper is not a QObject, so signal contexts use the native widget.
    // The cancel button stops the foreground operation only.
    QObject::connect(data->cancel, &QPushButton::clicked, root, [data] {
        if (data->foreground_id != 0) {
            data->foreground_cancel.request_stop();
        }
    });

    // The badge names no command: it reports the click, and the host decides what opens (appfw-command-binding.md 2.10
    // keeps the same rule for every other item appfw creates).
    QObject::connect(data->background_button, &QPushButton::clicked, root, [data] {
        EventArgs args;
        data->self->tasks_requested.trigger(*data->self, args);
    });

    data->timer = new QTimer(root);
    data->timer->setSingleShot(true);
    QObject::connect(data->timer, &QTimer::timeout, root, [data] { data->self->refresh(); });

    data->hosts_changed = vn::appfw::ProgressHost::changed().connect([data] { Impl::onHostsChanged(data); });

    // The bar is hidden until an operation shows up; pick up an operation that is already
    // running, so that embedding the presenter mid-operation does not wait for the next change.
    data->self->refresh();

    root->setVisible(false);
}

ProgressPresenter::~ProgressPresenter()
{
    // d is deleted by UIElement
}

bool ProgressPresenter::isBusy() const
{
    // Any active host (foreground or background) keeps the presenter engaged.
    return vn::appfw::ProgressHost::hasActiveHosts();
}

void ProgressPresenter::refresh()
{
    using namespace std::chrono;

    auto* const data = dptr();
    const auto  now  = steady_clock::now();

    // ONE registry answer: the foreground chain and the hosts beside it, sampled under one lock. Asking twice would let
    // a host that registered between the calls be counted as background while it is already on the stack (2.2).
    const vn::appfw::ProgressHost::View view     = vn::appfw::ProgressHost::currentView();
    const std::vector<vn::appfw::ProgressHost::Snapshot>& chain = view.foreground;

    // The owner of the bar, and since when the OPERATION has been showing. The identity, not a pointer, is what
    // survives the operation destroying its host on another thread; a nested child taking over keeps the bar visible,
    // so nesting does not make it blink.
    const bool          has_foreground = !chain.empty();
    const std::uint64_t foreground_id  = has_foreground ? chain.back().id : 0;

    // An operation WAITING for the user (a prompt or a picker) is alive but not working: the bar, its cancel and the
    // show delay belong to the presented work, so they stop while the host is waiting and start over when it resumes
    // (appfw-progress.md 2.6). The host stays tracked, so the cancel source is in place when work resumes.
    const bool presenting = has_foreground && !chain.back().waiting;

    // The show delay belongs to the foreground CHAIN, not to whichever host drives it right now: it starts when a
    // chain appears and keeps running while a nested child takes over. Restarting it per host would let a chain of
    // stages each shorter than 400 ms run without the bar ever appearing.
    if (presenting && !data->had_foreground) {
        data->host_seen_at = now;
    }
    data->had_foreground = presenting;

    if (foreground_id != data->foreground_id) {
        data->foreground_id     = foreground_id;
        data->foreground_cancel = has_foreground ? chain.back().cancelSource : std::stop_source{};
    }
    if (!presenting) {
        data->bar_visible = false;
    }

    if (presenting && !data->bar_visible && duration_cast<milliseconds>(now - data->host_seen_at).count() >= kShowDelayMs) {
        data->bar_visible = true;
    }
    const bool bar_shown = data->bar_visible && presenting;

    // APPLY THE WHOLE PRESENTATION, every refresh. Writing only the fields that "changed" is what lets a value from the
    // previous operation survive into this one (the bar showing the last 100 %, a message without its bar, a cancel
    // button for a background-only cluster); the widget state here is a function of the view and the show gate, never a
    // memory. Hidden fields are written too, so nothing stale is left behind for the next appearance.
    data->bar->setVisible(bar_shown);
    data->cancel->setVisible(bar_shown);
    data->stage_label->setVisible(bar_shown);
    // A requested stop is visible at once: the cancel control goes inert and the line says "Cancelling…" until the
    // operation unwinds. The fact is the shared stop state (`cancelSource.stop_requested()`), so the status bar
    // agrees with the task list and with a cancel requested from anywhere else.
    const bool cancelling = bar_shown && chain.back().cancelSource.stop_requested();
    data->cancel->setEnabled(!cancelling);
    if (bar_shown) {
        const auto& fg = chain.back();

        // The message is the only element that may change width, and it sits after every control; eliding keeps the
        // cluster compact, and the tooltip keeps the full text readable. While cancelling, the line states that and
        // the stage stays readable in the tooltip.
        const QString stage = stageText(chain);
        const QString text  = cancelling ? translate("appfw", "Cancelling…") : stage;
        const QString shown = QFontMetrics(data->stage_label->font()).elidedText(text, Qt::ElideMiddle, kStageTextWidthPx);
        data->stage_label->setText(shown);
        data->stage_label->setToolTip(shown == stage ? QString() : stage);

        // Determinate exactly while the host reports progress: `position == 0` is the ONE rule the task list draws by
        // as well (appfw-progress.md N5). A remembered "has reported" flag would keep a determinate 0 % after the same
        // host restarted its scale - the state that means "busy" again.
        if (fg.position > 0.0) {
            data->bar->setRange(0, 1000);
            data->bar->setValue(static_cast<int>(fg.position * 1000));
            data->bar->setTextVisible(true);
            // The percentage alone: the stage message is the label right after the bar, so the bar never repeats it.
            data->bar->setFormat(QStringLiteral("%p%"));
        }
        else {
            // No progress reported yet: show an indeterminate busy bar.
            data->bar->setRange(0, 0);
            data->bar->setTextVisible(false);
        }
    }
    else {
        data->stage_label->clear();
        data->stage_label->setToolTip(QString());
        data->bar->setRange(0, 0);
        data->bar->setValue(0);
        data->bar->setTextVisible(false);
    }

    // Background activity badge (parallel tasks running alongside). Its count comes from the same view as the chain.
    const std::size_t bg_count    = view.backgroundCount();
    const bool        badge_shown = bg_count > 0;
    data->background_button->setVisible(badge_shown);
    data->background_button->setText(badge_shown ? translate("appfw", "Background %1").arg(static_cast<int>(bg_count)) : QString());

    // Overall visibility: foreground bar past the threshold, or background
    // activity; hide shortly after everything drains.
    const bool want_show = bar_shown || badge_shown;
    if (want_show) {
        data->hide_pending = false;
        setVisible(true);
    }
    else if (isVisible()) {
        if (!data->hide_pending) {
            data->hide_pending = true;
            data->hide_at      = now + milliseconds(kHideDelayMs);
        }
        if (now >= data->hide_at) {
            setVisible(false);
            data->hide_pending = false;
        }
    }
    else {
        // Already hidden: nothing to wait for, and arming a wakeup would only make an idle
        // window wake up again to hide what is hidden.
        data->hide_pending = false;
    }

    // Arm the one timer this presenter ever holds, for the deadline that is actually pending:
    // the bar appearing, or the bar hiding. With none pending there is no timer at all.
    std::optional<steady_clock::time_point> next_due;
    if (presenting && !data->bar_visible) {
        next_due = data->host_seen_at + milliseconds(kShowDelayMs);
    }
    if (data->hide_pending && (!next_due || data->hide_at < *next_due)) {
        next_due = data->hide_at;
    }

    if (!next_due) {
        data->timer->stop();
        return;
    }

    const auto remaining = duration_cast<milliseconds>(*next_due - now).count();
    data->timer->start(remaining > 0 ? static_cast<int>(remaining) : 1);
}

inline auto ProgressPresenter::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto ProgressPresenter::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END
