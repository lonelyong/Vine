#pragma once

#include <QEvent>
#include <QObject>
#include <QSlider>
#include <QWidget>

namespace robotstudio
{

/**
 * @brief Keeps a scroll gesture from editing a numeric control it happens to pass over.
 *
 * @details
 * - A DOCK SCROLLS; A CONTROL EDITS ONLY WHEN IT WAS THE TARGET: a wheel event over a slider, or over a spin box that
 *   does not hold the focus, is a scroll meant for the panel around it. Qt's own handlers apply it to the widget under
 *   the pointer instead, so scrolling a teaching dock would pose the robot and scrolling the link form would change a
 *   limit a later Apply writes (`G11`).
 * - A SLIDER NEVER TAKES THE WHEEL: it has no focused-wheel step worth keeping - a slider is dragged or keyed. A spin
 *   box keeps its wheel while it holds the focus, because a step there is the one gesture the user aimed at it.
 * - ONE GUARD PER PANEL, INSTALLED ON EVERY NUMERIC CONTROL: the rule is stated once and a new field cannot forget it,
 *   rather than each panel swallowing wheel events in its own subclass (`G1`, `G6`).
 */
class WheelGuard final : public QObject {
  public:
    /// @brief Builds the filter; nothing is guarded until `install()`.
    explicit WheelGuard(QObject* parent = nullptr)
      : QObject(parent)
    {}

    /**
     * @brief Guards one control's wheel events.
     *
     * @param control The control to filter; a null one is ignored.
     */
    void install(QWidget* control)
    {
        if (control != nullptr) {
            control->installEventFilter(this);
        }
    }

  protected:
    /**
     * @brief Swallows a wheel event the control must not act on.
     *
     * @param watched The object the event targets.
     * @param event   The event.
     * @return true when the event was swallowed, so the control never sees it.
     */
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() != QEvent::Wheel) {
            return QObject::eventFilter(watched, event);
        }
        const auto* control = qobject_cast<const QWidget*>(watched);
        if (control == nullptr) {
            return false;
        }
        if (qobject_cast<const QSlider*>(control) == nullptr && control->hasFocus()) {
            return false; // a focused spin box keeps the step the user aimed at it
        }
        return true;
    }
};

} // namespace robotstudio
