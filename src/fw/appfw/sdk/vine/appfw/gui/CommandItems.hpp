#pragma once

#include <functional>
#include <initializer_list>
#include <memory>
#include <span>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>

#include "Backstage.hpp"
#include "Gui.hpp"
#include "Icon.hpp"
#include "RibbonAction.hpp"
#include "RibbonButton.hpp"
#include "RibbonGroup.hpp"

VN_APPFWGUI_NS_BEGIN

/**
 * @brief One entry of a generated command catalogue: a command item, or a divider between the entries around it.
 *
 * @details
 * - The command name is the entry's identity; text and icon are presentation only.
 * - `checked` is the item's "is this mode on now" answer (RibbonButton::setCheckedProvider()); an empty function leaves
 *   the toggle to the caller.
 * - The value describes one item and is consumed while the catalogue is built; the created button or action owns the
 *   state afterwards.
 * - A divider is written with divider(); it is emitted only between two shown command items.
 */
struct CommandItem {
    /// Item label; already translated.
    String text;

    /// Icon resource path.
    String icon;

    /// Canonical command name the item is bound to (the item's identity).
    String command;

    /// "Is this mode on now"; empty leaves the toggle to the caller.
    std::function<bool()> checked;

    /// true marks a divider rather than a command item; use divider() to spell one.
    bool separator = false;
};

/**
 * @brief Returns the divider that separates the entries around it.
 *
 * @return A divider entry; it is emitted only between two shown command items.
 */
inline CommandItem divider()
{
    CommandItem entry;
    entry.separator = true;
    return entry;
}

/**
 * @brief Builds one ribbon group from the entries the product shows, or answers nullptr when it shows none.
 *
 * @details
 * - THE POLICY IS ASKED BEFORE ANYTHING IS CREATED: an entry whose command the product does not show
 *   (`CommandPolicy::isShown()`, see AppConfig::commands) gets no button, and a group with no button is never returned,
 *   so a caller that adds only a non-null group never adds an empty container.
 * - A divider is the one layout fact the builder owns: it is emitted when a shown item precedes it and a shown item
 *   follows it, so hiding one side of a block takes the divider with it.
 * - Every item is a large button, the shape both shipped catalogues use; a product that needs another size builds the
 *   button itself and asks `CommandPolicy::isShown()` the same way.
 * - This is the one implementation of that rule (`appfw-command-binding.md` §2.8); a catalogue that builds its items by
 *   hand asks the same predicate itself.
 *
 * @param id      Group id (RibbonGroup::setId).
 * @param title   Group title; already translated.
 * @param entries Ordered entries; a divider() separates blocks.
 * @param policy  Product command policy (AppConfig::commands).
 * @return The populated group, or nullptr when no entry is shown. The caller owns the wrapper until it adds the group
 *         to a tab, which adopts the panel widget.
 */
[[nodiscard]] inline RibbonGroup* buildCommandGroup(const String& id, const String& title,
                                                    std::initializer_list<CommandItem> entries, const CommandPolicy& policy)
{
    RibbonGroup* group             = nullptr;
    bool         shown             = false;
    bool         pending_separator = false;

    for (const CommandItem& entry : entries) {
        if (entry.separator) {
            pending_separator = true;
            continue;
        }
        if (!policy.isShown(entry.command)) {
            continue;
        }
        if (group == nullptr) {
            group = new RibbonGroup();
            group->setId(id);
            group->setTitle(title);
        }
        if (pending_separator && shown) {
            group->addSeparator();
        }
        pending_separator = false;

        auto* button = new RibbonButton();
        button->setText(entry.text);
        button->setIcon(Icon(entry.icon));
        button->setButtonSize(RibbonItemSize::Large);
        button->setCommand(entry.command);
        if (entry.checked) {
            button->setCheckedProvider(entry.checked);
        }
        group->addButton(button);
        shown = true;
    }

    return group;
}

/**
 * @brief Appends one command item to a Backstage page unless the product keeps the command off its surface.
 *
 * @details
 * - THE ENTRY EXISTS ONLY WHEN THE POLICY SHOWS IT: a command the product hides or excludes produces no item, so a
 *   caller that adds a page only when this answers non-null never adds a navigation page left with nothing
 *   (`appfw-command-binding.md` §2.8).
 * - The page does not own the item (BackstagePage::addItem()), so the action must outlive the page's widget: the caller
 *   keeps it, or leaves it to a shell that lives for the process lifetime.
 *
 * @param page    Page that receives the item.
 * @param text    Entry label; already translated.
 * @param icon    Icon resource path.
 * @param command Canonical command name the item is bound to.
 * @param policy  Product command policy (AppConfig::commands).
 * @return The added item, or nullptr when the policy does not show the command.
 */
[[nodiscard]] inline RibbonAction* addBackstageCommand(BackstagePage& page, const String& text, const String& icon,
                                                       const String& command, const CommandPolicy& policy)
{
    if (!policy.isShown(command)) {
        return nullptr;
    }
    auto* item = new RibbonAction();
    item->setText(text);
    item->setIcon(Icon(icon));
    item->setCommand(command);
    page.addItem(item);
    return item;
}

/**
 * @brief One entry a Backstage page offers: its label, its icon and the command (with optional fixed values) it binds.
 *
 * @details
 * - The vocabulary is the one `addBackstageCommand()` builds a row with, stated as a value so a page can be assembled
 *   from a list: a label, an icon, a command name and the values the entry always states.
 * - An empty `arguments` means the command asks for its values when chosen; a non-empty set is dispatched as stated
 *   (`RibbonAction::setCommand(name, arguments)`). "Empty" is the whole carrier - no tokens AND no typed values
 *   (`CommandArguments::empty()` alone counts tokens only, and `fromValues()` produces values with no tokens).
 */
struct BackstageCommandEntry {
    /// Entry label; already translated.
    String           text;
    /// Entry icon; a null icon leaves the row without one.
    Icon             icon;
    /// Canonical command name the entry is bound to.
    String           command;
    /// Fixed values the entry dispatches; empty = the command asks.
    CommandArguments arguments;
};

/**
 * @brief A page built from policy-filtered command entries, with the actions it shows (the page does not own them).
 */
struct BackstageCommandPage {
    /// The page, or null when every entry was hidden by the policy.
    std::unique_ptr<BackstagePage> page;
    /// The actions the page shows, in entry order; kept alive beside the page widget.
    std::vector<std::unique_ptr<RibbonAction>> items;

    /**
     * @brief Reports whether the page exists (at least one entry was shown).
     *
     * @return true when the page was built; false when every entry was hidden.
     */
    explicit operator bool() const noexcept
    {
        return page != nullptr;
    }
};

/**
 * @brief Builds one Backstage page from the entries the product shows, or nothing when every entry is hidden.
 *
 * @details
 * - ONE RULE, ONE PLACE: an entry whose command the policy does not show (`CommandPolicy::isShown()`) produces no
 *   item, and a page left with no item is not built - the same rule `addBackstageCommand()` applies per row and
 *   `buildCommandGroup()` applies per group (`appfw-command-binding.md` 2.8).
 * - The page's id, title, icon, role and provider are the caller's facts; the helper knows no page name.
 *
 * @param id       Page id (BackstagePage::setId).
 * @param title    Page title; already translated.
 * @param icon     Page icon; a null icon leaves the page without one.
 * @param role     Page role that orders it among its siblings.
 * @param provider Contributor id the page carries (BackstagePage::setProvider).
 * @param entries  Entries the page offers, in order.
 * @param policy   Product command policy (AppConfig::commands).
 * @return The page and its owned actions, or an empty result when no entry is shown.
 */
[[nodiscard]] inline BackstageCommandPage buildBackstageCommandPage(const String& id, const String& title, const Icon& icon,
                                                                     BackstagePageRole role, const String& provider,
                                                                     std::span<const BackstageCommandEntry> entries,
                                                                     const CommandPolicy&               policy)
{
    BackstageCommandPage built;
    for (const BackstageCommandEntry& entry : entries) {
        if (!policy.isShown(entry.command)) {
            continue;
        }
        auto item = std::make_unique<RibbonAction>();
        item->setText(entry.text);
        if (!entry.icon.isNull()) {
            item->setIcon(entry.icon);
        }
        if (entry.arguments.empty() && entry.arguments.values().empty()) {
            item->setCommand(entry.command);
        }
        else {
            item->setCommand(entry.command, entry.arguments);
        }
        built.items.push_back(std::move(item));
    }
    if (built.items.empty()) {
        return built;
    }

    built.page = std::make_unique<BackstagePage>();
    built.page->setId(id);
    built.page->setTitle(title);
    if (!icon.isNull()) {
        built.page->setIcon(icon);
    }
    built.page->setRole(role);
    built.page->setProvider(provider);
    for (const auto& item : built.items) {
        built.page->addItem(item.get());
    }
    return built;
}

VN_APPFWGUI_NS_END
