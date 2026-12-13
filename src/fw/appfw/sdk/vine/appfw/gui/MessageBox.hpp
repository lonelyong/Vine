#pragma once

#include <vine/appfw/gui/Window.hpp>

VN_APPFWGUI_NS_BEGIN



/**
 * @brief Buttons shown in the box: a single button or a preset combination.
 */
enum class MessageBoxButton : uint32_t
{
    None   = 0,      // No buttons.
    Ok     = 1,      // OK.
    Cancel = 2 << 0, // Cancel.
    Yes    = 2 << 1, // Yes.
    No     = 2 << 2, // No.

    Custom1 = 2 << 10,
    Custom2 = 2 << 11,
    Custom3 = 2 << 12,
    Custom4 = 2 << 13,
};

VN_ENABLE_ENUM_FLAGS(MessageBoxButton);

/**
 * @brief Icon displayed in the box.
 */
enum class MessageBoxIcon : uint8_t
{
    None,        // No icon.
    Information, // Information icon.
    Warning,     // Warning icon.
    Critical,    // Critical icon.
    Question,    // Question icon.
};

/**
 * @brief Modal message box dialog (information / warning / critical /
 * question).
 *
 * Window-based wrapper around QMessageBox: titles, texts and other content use
 * framework types, and the buttons are chosen from the framework's own Button
 * presets instead of Qt enums. A box can be built and shown directly through
 * the instance API, or shown through the synchronous static helpers:
 *
 * @code
 * MessageBox box(parent);
 * box.setWindowTitle(u8"Delete");
 * box.setText(u8"Delete this object?");
 * box.setIcon(MessageBoxIcon::Question);
 * box.setButtons(MessageBoxButton::Yes | MessageBoxButton::No | MessageBoxButton::Cancel);
 * if (box.exec() == MessageBoxButton::Yes) {
 *     // ...
 * }
 *
 * MessageBox::warning(this, u8"Invalid name", u8"Name must not be empty.");
 * @endcode
 *
 * The native box must be created and shown on the GUI thread. The static
 * helpers may be called from any thread; they dispatch to the GUI thread and
 * block until the box has been handled.
 */
class VN_APPFW_API MessageBox : public Window {
    VN_OBJECT_META_DECL;


  public:
    /**
     * @brief Constructs an empty message box.
     *
     * Configure the box with the setters before showing it with exec() or
     * show().
     *
     * @param owner Owner widget
     */
    explicit MessageBox(Window* owner = nullptr);
    ~MessageBox() override;

  public:
    /**
     * @brief Message text shown in the box.
     */
    void   setText(const String& text);
    String text() const;
    /**
     * @brief Icon displayed in the box.
     */
    void           setIcon(MessageBoxIcon icon);
    MessageBoxIcon icon() const;
    /**
     * @brief Which buttons the box offers (a single preset).
     */
    void             setButtons(MessageBoxButton buttons);
    MessageBoxButton buttons() const;
    /**
     * @brief Single button activated by pressing Enter.
     */
    void setDefaultButton(MessageBoxButton button);
    /**
     * @brief Whether an explicit default button has been set.
     */
    bool hasDefaultButton() const;

  public:
    /**
     * @brief Runs the box modally and reports the clicked button.
     *
     * @return The button the user clicked; a box dismissed without a button is
     * reported as Cancel.
     */
    MessageBoxButton exec();

  public:
    /**
     * @brief Shows an information box.
     *
     * @param owner   Owner window.
     * @param title   Window title; an empty title falls back to a default.
     * @param text    Message text (line breaks allowed).
     * @param buttons Buttons to show; defaults to Ok.
     * @return The button the user clicked.
     */
    static MessageBoxButton information(Window* owner, const String& title, const String& text, MessageBoxButton buttons = MessageBoxButton::Ok);

    /**
     * @brief Shows a warning box.
     *
     * @param owner   Owner window.
     * @param title   Window title; an empty title falls back to a default.
     * @param text    Warning text (line breaks allowed).
     * @param buttons Buttons to show; defaults to Ok.
     * @return The button the user clicked.
     */
    static MessageBoxButton warning(Window* owner, const String& title, const String& text, MessageBoxButton buttons = MessageBoxButton::Ok);

    /**
     * @brief Shows a critical error box.
     *
     * @param owner   Owner window.
     * @param title   Window title; an empty title falls back to a default.
     * @param text    Error text (line breaks allowed).
     * @param buttons Buttons to show; defaults to Ok.
     * @return The button the user clicked.
     */
    static MessageBoxButton critical(Window* owner, const String& title, const String& text, MessageBoxButton buttons = MessageBoxButton::Ok);

    /**
     * @brief Shows a question box.
     *
     * @param owner          Owner window.
     * @param title          Window title; an empty title falls back to a default.
     * @param text           Question text (line breaks allowed).
     * @param buttons        Buttons to show; defaults to YesNo.
     * @param default_button Button activated by pressing Enter; defaults to No.
     * @return The button the user clicked.
     */
    static MessageBoxButton question(Window*          owner,
                                     const String&    title,
                                     const String&    text,
                                     MessageBoxButton buttons        = MessageBoxButton::Ok,
                                     MessageBoxButton default_button = MessageBoxButton::Ok);

  private:
    void apply();

  private:
    struct Impl;
    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
