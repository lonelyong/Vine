#include "ConsoleInputLine.hpp"

#include <QEvent>
#include <QKeyEvent>
#include <QKeySequence>

VN_APPFWGUI_NS_BEGIN

bool ConsoleInputLine::event(QEvent* e)
{
    if (e->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(e);
        if (key->key() == Qt::Key_Tab && key->modifiers() == Qt::NoModifier) {
            if (on_tab) {
                on_tab();
            }
            return true;
        }
    }
    return QLineEdit::event(e);
}

void ConsoleInputLine::keyPressEvent(QKeyEvent* e)
{
    switch (e->key()) {
    case Qt::Key_Escape:
        if (on_escape) {
            on_escape();
        }
        return;
    case Qt::Key_Up:
        if (on_history_up) {
            on_history_up();
        }
        return;
    case Qt::Key_Down:
        if (on_history_down) {
            on_history_down();
        }
        return;
    default: break;
    }

    // The picker's inline button cannot take focus, so the keyboard needs its own way to it - and only while a read
    // actually offers one (on_browse is cleared together with the button).
    if (on_browse && e->matches(QKeySequence::Open)) {
        on_browse();
        return;
    }

    QLineEdit::keyPressEvent(e);
}

VN_APPFWGUI_NS_END
