#include "WheelGuard.hpp"

#include <QEvent>
#include <QObject>
#include <QSlider>
#include <QWidget>

namespace robotstudio
{

WheelGuard::WheelGuard(QObject* parent)
  : QObject(parent)
{}

void WheelGuard::install(QWidget* control)
{
    if (control != nullptr) {
        control->installEventFilter(this);
    }
}

bool WheelGuard::eventFilter(QObject* watched, QEvent* event)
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

} // namespace robotstudio
