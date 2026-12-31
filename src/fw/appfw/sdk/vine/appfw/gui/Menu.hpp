#pragma once

#include <functional>

#include <vine/String.hpp>

#include "Gui.hpp"
#include "UIElement.hpp"

VN_APPFWGUI_NS_BEGIN

class RibbonAction;

/**
 * @brief A native popup menu built from actions, separators and submenus.
 *
 * @details
 * - PRESENTATION ONLY: the menu owns the native `QMenu`, arranges its actions, trims leading/trailing/duplicate
 *   separators and empty submenus, makes tooltips visible on every level, and closes when its lifetime guard is
 *   destroyed. It knows no command manager, product policy or application layer.
 * - EVERY ACTION ENTRY IS ONE MENU-OWNED `RibbonAction`: `addAction(text, icon)` returns the unbound wrapper for
 *   `setCommand()` or external event wiring; `addAction(text, on_trigger, icon, checked)` wires a plain callback and
 *   optional checked provider to the same wrapper. The menu itself never inspects a command.
 * - The menu is built once at the gesture and lives until this object is destroyed. `exec()` runs it modally.
 *
 * @note Application (GUI) thread only: the native menu and actions touch widgets.
 */
class VN_APPFW_API Menu : public UIElement {
    VN_OBJECT_META_DECL

  public:
    /**
     * @brief Creates an empty menu whose lifetime is guarded by @p lifetime_guard.
     *
     * @details
     * - The guard is an optional native object whose destruction closes this menu (the host widget or panel). It is
     *   neither owned by the menu nor owns the menu; the connection only closes the popup while it is up.
     *
     * @param lifetime_guard Native object whose destruction cancels this menu; may be null.
     */
    explicit Menu(UIObject* lifetime_guard = nullptr);

    ~Menu() override;

    Menu(const Menu&)            = delete;
    Menu& operator=(const Menu&) = delete;

  public:
    /**
     * @brief Adds an action owned by this menu and returns its wrapper.
     *
     * @details
     * - The wrapper is a generic `RibbonAction`: the caller may call `setCommand(name)` / `setCommand(name, arguments)`
     *   to make it a view of a registered command, connect its `triggered` event, or leave it unbound. The menu itself
     *   never inspects a command.
     *
     * @param text Item label; already translated.
     * @param icon Icon resource path; empty leaves the action without one.
     * @return The added wrapper; borrowed, valid until this menu is destroyed.
     */
    RibbonAction& addAction(const String& text, const String& icon = {});

    /**
     * @brief Adds an action that runs @p on_trigger when chosen and returns its wrapper.
     *
     * @details
     * - When @p checked is non-empty the item is checkable and its checked state is re-read from the provider after
     *   every trigger; a throwing provider is logged and keeps the previous state.
     *
     * @param text       Item label; already translated.
     * @param on_trigger Callback run on the application thread when chosen; may be empty.
     * @param icon       Icon resource path; empty leaves the action without one.
     * @param checked    "Is this mode on now"; empty leaves the action without a toggle.
     * @return The added wrapper; borrowed, valid until this menu is destroyed.
     */
    RibbonAction& addAction(const String& text, std::function<void()> on_trigger, const String& icon = {},
                            std::function<bool()> checked = {});

    /**
     * @brief Adds a divider, shown only between two shown entries.
     */
    void addSeparator();

    /**
     * @brief Adds a child submenu owned by this menu.
     *
     * @param text Submenu title; already translated.
     * @param icon Icon resource path; empty leaves the submenu without one.
     * @return The child menu; borrowed, valid until this menu is destroyed. An empty child is omitted when the menu
     *         runs.
     */
    Menu& addSubmenu(const String& text, const String& icon = {});

    /**
     * @brief Reports whether any action, or any submenu containing one, is present.
     *
     * @details
     * - Separators do not count; a submenu counts only through an action it contains.
     *
     * @return true when the menu has at least one shown entry after trimming.
     */
    bool isEmpty() const noexcept;

    /**
     * @brief Runs the menu modally at a global desktop point.
     *
     * @details
     * - Leading, trailing and duplicate separators and empty submenus are pruned before the popup opens. An empty
     *   menu is not shown.
     *
     * @param global_position Top-left anchor in global desktop coordinates.
     */
    void exec(const Point& global_position);

  private:
    struct Impl;
    struct SubmenuTag {};
    Menu(SubmenuTag, UIObject* native, UIObject* lifetime_guard);

    void attachLifetimeGuard(UIObject* lifetime_guard);

    Impl*       dptr();
    const Impl* dptr() const;
};

VN_APPFWGUI_NS_END
