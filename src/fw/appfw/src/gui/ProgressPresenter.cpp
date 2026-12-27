#include <vine/appfw/gui/ProgressPresenter.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <vector>

#include <QColor>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QPointF>
#include <QPen>
#include <QProgressBar>
#include <QPushButton>
#include <QThread>
#include <QTimer>
#include <QtGlobal>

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

/// Slim progress track: the percentage is a fixed-width readout beside it, never painted over the chunk.
constexpr int kProgressBarWidthPx = 108;
constexpr int kProgressBarHeightPx = 10;
constexpr int kGlyphButtonSizePx = 18;
constexpr int kBackgroundBadgeHeightPx = 18;
constexpr int kBackgroundBadgeMinWidthPx = 34;

/// Small glyphs drawn in the palette's text colour so they stay legible across light and dark themes.
enum class Glyph
{
    Close,
    Tasks,
};

/**
 * @brief Renders one glyph at high resolution into an icon that carries normal and disabled colours.
 *
 * @param palette Palette whose text colours draw the two icon modes.
 * @param glyph   Glyph to draw.
 * @return The icon; never null.
 */
QIcon makeGlyphIcon(const QPalette& palette, const Glyph glyph)
{
    constexpr int kGlyphCanvasPx = 64;

    auto render = [glyph](const QColor& color) {
        QPixmap pixmap(kGlyphCanvasPx, kGlyphCanvasPx);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        QPen pen(color, 7.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        if (glyph == Glyph::Close) {
            painter.drawLine(QPointF(19, 19), QPointF(45, 45));
            painter.drawLine(QPointF(45, 19), QPointF(19, 45));
        }
        else {
            painter.drawLine(QPointF(26, 17), QPointF(47, 17));
            painter.drawLine(QPointF(26, 32), QPointF(47, 32));
            painter.drawLine(QPointF(26, 47), QPointF(47, 47));
            painter.setBrush(color);
            painter.setPen(Qt::NoPen);
            painter.drawEllipse(QPointF(14, 17), 3.5, 3.5);
            painter.drawEllipse(QPointF(14, 32), 3.5, 3.5);
            painter.drawEllipse(QPointF(14, 47), 3.5, 3.5);
        }
        return pixmap;
    };

    QIcon icon;
    icon.addPixmap(render(palette.color(QPalette::WindowText)), QIcon::Normal, QIcon::Off);
    icon.addPixmap(render(palette.color(QPalette::Disabled, QPalette::WindowText)), QIcon::Disabled, QIcon::Off);
    return icon;
}

/**
 * @brief Flat icon button whose glyph follows the palette (light/dark switches re-tint it).
 */
class GlyphButton : public QPushButton {
  public:
    GlyphButton(const Glyph glyph, QWidget* parent)
      : QPushButton(parent)
      , glyph_(glyph)
    {
        setFlat(true);
        setCursor(Qt::PointingHandCursor);
        setIconSize(QSize(12, 12));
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
        setIcon(makeGlyphIcon(palette(), glyph_));
    }

    Glyph glyph_;
};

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

    QProgressBar* bar               = nullptr;
    QLabel*       percent_label     = nullptr;
    QLabel*       stage_label       = nullptr;
    QPushButton*  background_button = nullptr;
    QPushButton*  cancel            = nullptr;
    QTimer*       timer             = nullptr;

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

    // The status item container supplies the outer horizontal padding; the cluster only spaces its own controls.
    auto* layout = new QHBoxLayout(root);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    // Palette-driven flat chrome: a slim track with a rounded highlight chunk, a fixed-width percentage beside it,
    // borderless icon buttons and a compact background badge. Neutral translucent greys read on light and dark.
    root->setStyleSheet(
      QStringLiteral(
        "QProgressBar#progressBar { border: 1px solid rgba(127, 127, 127, 70); border-radius: 5px;"
        " background-color: rgba(127, 127, 127, 28); }"
        "QProgressBar#progressBar::chunk { border-radius: 4px; background-color: palette(highlight); }"
        "QLabel#progressPercent, QLabel#progressLabel { color: palette(window-text); }"
        "QPushButton#progressCancel { border: none; border-radius: 4px; padding: 0; background-color: transparent; }"
        "QPushButton#progressCancel:hover { background-color: rgba(127, 127, 127, 40); }"
        "QPushButton#progressCancel:pressed { background-color: rgba(127, 127, 127, 70); }"
        "QPushButton#progressCancel:disabled { background-color: transparent; }"
        "QPushButton#progressBackground { border: 1px solid rgba(127, 127, 127, 70); border-radius: 9px;"
        " padding: 0 6px 0 4px; background-color: rgba(127, 127, 127, 24); color: palette(window-text); }"
        "QPushButton#progressBackground:hover { background-color: rgba(127, 127, 127, 50); }"
        "QPushButton#progressBackground:pressed { background-color: rgba(127, 127, 127, 75); }"));

    // THE CONTROLS COME FIRST AND THE MESSAGE LAST: bar, percent, cancel and badge are fixed-width, so the only
    // element whose size changes - the stage text - sits after all of them and nothing moves when it does. The
    // percentage is a separate fixed-width readout beside the slim track: painting text over a partially filled
    // rounded chunk makes it unreadable, and an indeterminate bar has no percentage to show (the readout stays in
    // the layout as a blank fixed-width cell so the controls after it never shift).
    data->bar = new QProgressBar(root);
    data->bar->setObjectName(QStringLiteral("progressBar"));
    data->bar->setRange(0, 1000);
    data->bar->setFixedSize(kProgressBarWidthPx, kProgressBarHeightPx);
    data->bar->setTextVisible(false);
    layout->addWidget(data->bar);

    data->percent_label = new QLabel(root);
    data->percent_label->setObjectName(QStringLiteral("progressPercent"));
    data->percent_label->setFixedWidth(QFontMetrics(data->percent_label->font()).horizontalAdvance(QStringLiteral("100%")) + 2);
    data->percent_label->setAlignment(Qt::AlignVCenter | Qt::AlignRight);
    data->percent_label->setTextFormat(Qt::PlainText);
    layout->addWidget(data->percent_label);

    // A flat painted close glyph with the translated tooltip instead of a text button: the same action affordance
    // as the tab strip and the config window, language-neutral and fixed-size, with the palette-driven icon re-tinted
    // on a theme change. The tooltip and accessible name spell the action the task list uses: cancel the operation
    // (the whole chain), not one stage.
    data->cancel = new GlyphButton(Glyph::Close, root);
    data->cancel->setObjectName(QStringLiteral("progressCancel"));
    data->cancel->setToolTip(translate("appfw", "Cancel operation"));
    data->cancel->setAccessibleName(translate("appfw", "Cancel operation"));
    data->cancel->setFixedSize(kGlyphButtonSizePx, kGlyphButtonSizePx);
    data->cancel->setIconSize(QSize(13, 13));
    layout->addWidget(data->cancel);

    data->background_button = new GlyphButton(Glyph::Tasks, root);
    data->background_button->setObjectName(QStringLiteral("progressBackground"));
    data->background_button->setVisible(false);
    data->background_button->setFixedHeight(kBackgroundBadgeHeightPx);
    data->background_button->setMinimumWidth(kBackgroundBadgeMinWidthPx);
    layout->addWidget(data->background_button);

    data->stage_label = new QLabel(root);
    data->stage_label->setObjectName(QStringLiteral("progressLabel"));
    data->stage_label->setMaximumWidth(kStageTextWidthPx);
    data->stage_label->setVisible(false);
    data->stage_label->setTextFormat(Qt::PlainText);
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
    // so nesting does not make it blink. `chain` already omits waiting hosts: an operation waiting for the user reads
    // as no foreground chain, so its bar disappears and the show delay starts over when work resumes.
    const bool          has_foreground = !chain.empty();
    const std::uint64_t foreground_id  = has_foreground ? chain.back().id : 0;

    // The show delay belongs to the foreground CHAIN, not to whichever host drives it right now: it starts when a
    // chain appears and keeps running while a nested child takes over. Restarting it per host would let a chain of
    // stages each shorter than 400 ms run without the bar ever appearing.
    if (has_foreground && !data->had_foreground) {
        data->host_seen_at = now;
    }
    data->had_foreground = has_foreground;

    if (foreground_id != data->foreground_id) {
        data->foreground_id     = foreground_id;
        data->foreground_cancel = has_foreground ? chain.back().cancelSource : std::stop_source{};
        if (!has_foreground) {
            data->bar_visible = false;
        }
    }

    if (has_foreground && !data->bar_visible && duration_cast<milliseconds>(now - data->host_seen_at).count() >= kShowDelayMs) {
        data->bar_visible = true;
    }
    const bool bar_shown = data->bar_visible && has_foreground;

    // APPLY THE WHOLE PRESENTATION, every refresh. Writing only the fields that "changed" is what lets a value from the
    // previous operation survive into this one (the bar showing the last 100 %, a message without its bar, a cancel
    // button for a background-only cluster); the widget state here is a function of the view and the show gate, never a
    // memory. Hidden fields are written too, so nothing stale is left behind for the next appearance.
    data->bar->setVisible(bar_shown);
    data->percent_label->setVisible(bar_shown);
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
        const QString stage   = stageText(chain);
        const QString message = cancelling ? translate("appfw", "Cancelling…") : stage;
        const QString shown   = QFontMetrics(data->stage_label->font()).elidedText(message, Qt::ElideMiddle, kStageTextWidthPx);
        data->stage_label->setText(shown);
        data->stage_label->setToolTip(cancelling ? stage : (shown == message ? QString() : message));

        // Determinate exactly while the host reports progress: `position == 0` is the ONE rule the task list draws by
        // as well (appfw-progress.md N5). A remembered "has reported" flag would keep a determinate 0 % after the same
        // host restarted its scale - the state that means "busy" again.
        if (fg.position > 0.0) {
            const int value = qBound(0, static_cast<int>(fg.position * 1000.0), 1000);
            data->bar->setRange(0, 1000);
            data->bar->setValue(value);
            data->percent_label->setText(QStringLiteral("%1%").arg(qRound(value / 10.0)));
        }
        else {
            // No progress reported yet: show an indeterminate busy bar with an empty (reserved) percent cell.
            data->bar->setRange(0, 0);
            data->bar->setValue(0);
            data->percent_label->clear();
        }
    }
    else {
        data->stage_label->clear();
        data->stage_label->setToolTip(QString());
        data->bar->setRange(0, 0);
        data->bar->setValue(0);
        data->bar->setTextVisible(false);
        data->percent_label->clear();
    }

    // Background activity badge (parallel tasks running alongside). Its count comes from the same view as the chain;
    // the glyph and number stay compact and the translated phrase remains the tooltip/accessibility text.
    const std::size_t bg_count    = view.backgroundCount();
    const bool        badge_shown = bg_count > 0;
    data->background_button->setVisible(badge_shown);
    if (badge_shown) {
        const QString description = translate("appfw", "Background %1").arg(static_cast<int>(bg_count));
        data->background_button->setText(QString::number(bg_count));
        data->background_button->setToolTip(description);
        data->background_button->setAccessibleName(description);
    }
    else {
        data->background_button->setText(QString());
        data->background_button->setToolTip(QString());
        data->background_button->setAccessibleName(QString());
    }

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
    if (has_foreground && !data->bar_visible) {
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
