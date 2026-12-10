#pragma once

#include <functional>
#include <optional>

#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/appfw_global.hpp>
#include <vine/appfw/gui/Window.hpp>

class QWidget;

VN_APPFWGUI_NS_BEGIN

/**
 * @brief A product-supplied presentation of one command's input: it asks, and answers the call.
 *
 * @details
 * - A form is a PRESENTATION, not a second grammar: it reads the declared parameters (and whatever the dispatch target
 *   says about the values it offers) and produces the arguments to APPEND to the call - the set discriminant (unless
 *   the set is the default one) followed by `--name value` pairs - or nothing when the user cancelled. The one
 *   dispatcher validator decides whether the call fits; the form neither parses a command line nor validates a value
 *   beyond "a required field was left blank", which is the one check a field is the only place to make.
 * - A form exists because a command's input may depend on a fact of the target the declaration cannot carry: a choice
 *   list that exists only while a particular document is open. The generated `CommandParameterDialog` is the fallback;
 *   the collector prefers a registered form for the command and uses the dialog otherwise (`CommandInputFormRegistry`).
 * - The COLLECTOR owns the form: it creates one per read, shows it with askModeless(), takes the single answer and
 *   dismisses it. A form never deletes itself, never dispatches, and never mutates a document.
 *
 * @warning
 * - Ask once: the handler must be invoked exactly once, on the application thread. `std::nullopt` means the user
 *   cancelled or closed the form; an empty `CommandArguments` is a real answer (nothing to ask, the command still runs).
 * - A form's widget may be an owned window of the host window (the generated dialog is): the wrapper then deletes
 *   itself WITH that widget when the window destroys it, so the collector releases a form only while its widget is
 *   alive. A form therefore presents a widget it owns - the `owns = false` spelling would split a pair the collector
 *   relies on.
 *
 * @note Application (GUI) thread only.
 */
class VN_APPFW_API CommandInputForm : public Window {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Called once with the answer, on the application thread.
     *
     * @details `std::nullopt` means the user cancelled or closed the form; an empty `CommandArguments` is a real answer.
     */
    using AnswerHandler = std::function<void(std::optional<vn::appfw::CommandArguments>)>;

    /**
     * @brief Shows the form (modelessly) and answers once through \a handler.
     *
     * @param handler Called exactly once with the arguments to dispatch, or `std::nullopt` when the user cancelled.
     */
    virtual void askModeless(AnswerHandler handler) = 0;

    /**
     * @brief Destroys the form; public because the collector owns it through a `std::unique_ptr`.
     */
    ~CommandInputForm() override;

  protected:
    /**
     * @brief Builds a form around a freshly created native widget (a QDialog), owning it.
     *
     * @param native Native top-level widget the form presents; the form owns it and destroys it.
     * @param owns   Whether destroying the form destroys \a native (default true).
     */
    explicit CommandInputForm(QWidget* native, bool owns = true);

    /**
     * @brief Builds a form from a data block a derived class provides; see Window's protected constructor.
     *
     * @param data   Data block, deriving from the private WindowData; owned by the element.
     * @param native Native top-level widget the form presents.
     * @param owns   Whether destroying the form destroys \a native (default true).
     */
    CommandInputForm(UIElementData* data, QWidget* native, bool owns = true);
};

VN_APPFWGUI_NS_END
