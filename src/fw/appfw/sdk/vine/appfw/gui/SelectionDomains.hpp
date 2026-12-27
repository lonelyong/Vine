#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <span>

#include <vine/Events.hpp>
#include <vine/String.hpp>

#include "Icon.hpp"

VN_APPFWGUI_NS_BEGIN

/**
 * @brief One selectable-domain choice offered by a view: stable id, display label and optional icon.
 *
 * @details
 * - `id` is a non-empty ASCII, product-local identity that is stable for the view (for example `face`); callers
 *   address domains by this id, never by an index or a product enum ordinal.
 * - `label` is the product's translated display text. Labels are presentation and may change (for example on a
 *   locale switch); ids are the lookup key.
 * - `icon` is the product's optional presentation glyph for the option; a null icon leaves the option text-only.
 *   Like `label`, it is never an identity or lookup key.
 */
struct SelectionDomainOption
{
    String id;    ///< Unique non-empty ASCII identity within the view's offered table.
    String label; ///< Translated display text for the option.
    Icon   icon;  ///< Optional presentation icon for the option; null means text-only.
};

/**
 * @brief The selection-domain ability of a view: what a click may select, not the selection itself.
 *
 * @details
 * - A view that lets a user switch the kind of thing a selection click targets derives this interface beside its own
 *   base, the same ability-not-taxonomy rule as `gui::View3D`: a consumer asks with
 *   `dynamic_cast<gui::SelectionDomains*>(view)` and a failed cast IS the answer "this view has no switchable
 *   selection domain". The framework keeps no taxonomy of view kinds and no registry of abilities.
 * - ONE ORDERED OPTION TABLE: `selectionDomains()` returns the view's sole ordered offered list, borrowed and valid
 *   for the view's lifetime. The table is non-empty for any implementation, carries only user-offerable domains, and
 *   has unique non-empty ASCII ids. The view's keyboard shortcuts read the same table, and the shared status
 *   presenter reads it through the ability; the option order is the shortcut order (`1`..`N` select the Nth option).
 * - WHAT DOES NOT CROSS: selection contents, keys, sets, modes, highlight state and the product's typed domain enum
 *   stay product-owned. The ability carries only presentation identity and the active-domain choice.
 * - NOT GATED ON ACTIVATION: like `View3D`, a view answers and switches its state before or after `activate()`. Calls
 *   and events are on the application (GUI) thread only.
 * - The interface's key function (`~SelectionDomains()`) is compiled in appfw's gui library, so a cross-plugin
 *   `dynamic_cast` from a plugin to the shared type lands on the same type information.
 */
class VN_APPFW_API SelectionDomains
{
  public:
    SelectionDomains() = default;
    virtual ~SelectionDomains();

  public:
    /**
     * @brief Returns the view's ordered offered selection domains.
     *
     * @return A non-empty borrowed span valid for the view's lifetime; option ids are unique and non-empty ASCII.
     */
    virtual std::span<const SelectionDomainOption> selectionDomains() const = 0;

    /**
     * @brief Returns the offered id of the currently active selection domain.
     *
     * @details
     * - When the view's active domain is a product-internal domain that is not offered in the option table, this
     *   answers an empty string.
     *
     * @return The active option's id, or an empty string when the active domain is not offered.
     */
    virtual String activeSelectionDomain() const = 0;

    /**
     * @brief Switches the active selection domain to the offered option named by @p id.
     *
     * @details
     * - Applies the product's typed domain transition (including its group retention/exclusivity rules).
     * - An empty or unknown id is refused and leaves the state unchanged.
     * - A valid offered id returns true; the already-active id is a successful no-op and raises no change event.
     * - A change raises `activeSelectionDomainChanged` once after the state is updated.
     *
     * @param id Offered option id to activate.
     * @return true when @p id is offered and is now active; false for an empty or unknown id.
     */
    virtual bool setActiveSelectionDomain(const String& id) = 0;

  public:
    /**
     * @brief Fired after the active selection domain changes from any source.
     *
     * @details
     * - Fired once after the view's active-domain state has been updated, for changes from keys, selection clicks,
     *   view APIs, a status presenter, commands or a first scene build.
     * - Carries no payload: handlers re-read `activeSelectionDomain()`.
     * - A same-value set or other no-op does not fire.
     */
    Event<SelectionDomains, EventArgs> activeSelectionDomainChanged;
};

VN_APPFWGUI_NS_END
