#include <vine/appfw/gui/Menu.hpp>

#include <memory>
#include <utility>
#include <vector>

#include <QAction>
#include <QMenu>
#include <QObject>
#include <QPoint>
#include <QPointer>

#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>
#include <vine/logging/Log.hpp>

#include "TextConversion.hpp"
#include "UIElementData.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(Menu, UIElement)

struct Menu::Impl : public UIElementData {
    /// All actions owned by this menu; each wrapper owns its native QAction.
    std::vector<std::unique_ptr<RibbonAction>> actions;
    /// Child menus created by addSubmenu(); the parent native menu owns their native QMenu.
    std::vector<std::unique_ptr<Menu>> submenus;
    /// Optional native object whose destruction closes this menu.
    QPointer<QObject> lifetime_guard;
};

namespace
{

/**
 * @brief Sets an action's toggle from a provider, treating a throwing provider as "keep the previous state".
 *
 * @param action   Action wrapper to update; borrowed.
 * @param provider Checked-state provider; borrowed.
 */
void applyChecked(RibbonAction& action, const std::function<bool()>& provider)
{
    try {
        action.setChecked(provider());
    }
    catch (...) {
        VN_LOGW("A menu action's checked-state provider threw; the item keeps its previous toggle state");
    }
}

/**
 * @brief Reports whether a native menu contains a non-separator entry, descending into submenus.
 *
 * @param menu Native menu to inspect.
 * @return true when an action or a non-empty submenu is present.
 */
bool hasEntry(const QMenu& menu)
{
    for (const QAction* action : menu.actions()) {
        if (action == nullptr || action->isSeparator()) {
            continue;
        }
        if (const QMenu* child = action->menu(); child != nullptr) {
            if (hasEntry(*child)) {
                return true;
            }
            continue;
        }
        return true;
    }
    return false;
}

/**
 * @brief Removes separators without a shown entry on both sides and empty submenus, recursively.
 *
 * @param menu Native menu to prune.
 * @return true when at least one shown entry remains.
 */
bool pruneMenu(QMenu& menu)
{
    const QList<QAction*> actions = menu.actions();
    QList<QAction*>       removed;
    QAction*              pending_separator = nullptr;
    bool                  any                = false;

    for (QAction* action : actions) {
        if (action == nullptr) {
            continue;
        }
        if (action->isSeparator()) {
            if (!any || pending_separator != nullptr) {
                removed.push_back(action);
            }
            else {
                pending_separator = action;
            }
            continue;
        }
        if (QMenu* child = action->menu(); child != nullptr) {
            if (!pruneMenu(*child)) {
                removed.push_back(action);
                continue;
            }
        }
        any               = true;
        pending_separator = nullptr;
    }
    if (pending_separator != nullptr) {
        removed.push_back(pending_separator);
    }
    for (QAction* action : removed) {
        menu.removeAction(action);
    }
    return any;
}

} // namespace

Menu::Menu(UIObject* lifetime_guard)
  : UIElement(new Impl(), new QMenu(nullptr))
{
    auto* const menu = impl<QMenu>();
    if (menu == nullptr) {
        return;
    }
    menu->setToolTipsVisible(true);
    attachLifetimeGuard(lifetime_guard);
}

Menu::Menu(SubmenuTag, UIObject* native, UIObject* lifetime_guard)
  : UIElement(new Impl(), native)
{
    // The parent native menu owns the child QMenu as its Qt child; this wrapper only carries the C++ state.
    setOwnsImpl(false);
    if (auto* const menu = impl<QMenu>(); menu != nullptr) {
        menu->setToolTipsVisible(true);
    }
    attachLifetimeGuard(lifetime_guard);
}

Menu::~Menu() = default;

void Menu::attachLifetimeGuard(UIObject* lifetime_guard)
{
    if (lifetime_guard == nullptr) {
        return;
    }
    auto* const menu = impl<QMenu>();
    if (menu == nullptr) {
        return;
    }
    dptr()->lifetime_guard = lifetime_guard;
    QObject::connect(lifetime_guard, &QObject::destroyed, menu, [menu](QObject*) { menu->close(); });
}

RibbonAction& Menu::addAction(const String& text, const String& icon)
{
    auto item = std::make_unique<RibbonAction>();
    item->setText(text);
    if (!icon.empty()) {
        item->setIcon(Icon(icon));
    }
    dptr()->actions.push_back(std::move(item));
    RibbonAction& added = *dptr()->actions.back();
    impl<QMenu>()->addAction(added.impl<QAction>());
    return added;
}

RibbonAction& Menu::addAction(const String& text, std::function<void()> on_trigger, const String& icon,
                              std::function<bool()> checked)
{
    RibbonAction&      action = addAction(text, icon);
    RibbonAction* const item  = &action;
    if (checked) {
        action.setCheckable(true);
        applyChecked(action, checked);
    }
    action.triggered
      .connect([item, trigger = std::move(on_trigger), checked = std::move(checked)](RibbonAction&, EventArgs&) {
          if (trigger) {
              trigger();
          }
          if (checked) {
              applyChecked(*item, checked);
          }
      })
      .detach();
    return action;
}

void Menu::addSeparator()
{
    if (auto* const menu = impl<QMenu>(); menu != nullptr) {
        menu->addSeparator();
    }
}

Menu& Menu::addSubmenu(const String& text, const String& icon)
{
    auto* const parent = impl<QMenu>();
    auto* const native = new QMenu(vn::appfw::detail::toQString(text), parent);
    if (!icon.empty()) {
        native->setIcon(Icon(icon).value());
    }
    auto child = std::unique_ptr<Menu>(new Menu(SubmenuTag{}, native, dptr()->lifetime_guard));
    parent->addMenu(native);
    dptr()->submenus.push_back(std::move(child));
    return *dptr()->submenus.back();
}

bool Menu::isEmpty() const noexcept
{
    const auto* const menu = impl<QMenu>();
    return menu == nullptr || !hasEntry(*menu);
}

void Menu::exec(const Point& global_position)
{
    auto* const menu = impl<QMenu>();
    if (menu == nullptr || !pruneMenu(*menu)) {
        return;
    }
    menu->exec(QPoint(global_position.x, global_position.y));
}

inline auto Menu::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto Menu::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END
