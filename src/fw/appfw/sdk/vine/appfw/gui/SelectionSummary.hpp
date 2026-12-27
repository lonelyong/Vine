#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <vine/Events.hpp>
#include <vine/String.hpp>

VN_APPFWGUI_NS_BEGIN

/**
 * @brief The view's display summary of its current selection (presentation text only).
 *
 * @details
 * - A view that has selectable content derives this ability beside `SelectionDomains`; a status presenter casts to it
 *   with `dynamic_cast` and shows the returned text in the status bar (`SelectionStatusPresenter`).
 * - `selectionSummary()` returns a product-translated, already-formatted summary (for example a selected item's name
 *   or `1 / 6 faces selected`), or an empty string when nothing is selected. Callers display it verbatim and never
 *   parse it; selection sets, keys, element identities and counts remain product state (G13).
 * - The interface's key function (`~SelectionSummary()`) is compiled in appfw's gui library, so a cross-plugin
 *   `dynamic_cast` from a plugin to the shared type lands on the same type information.
 * - Calls and events are on the application (GUI) thread only.
 */
class VN_APPFW_API SelectionSummary
{
  public:
    SelectionSummary() = default;
    virtual ~SelectionSummary();

  public:
    /**
     * @brief Returns the current selection's translated display summary.
     *
     * @return A non-empty display summary while something is selected, or an empty string when nothing is selected
     *         or the summary cannot be resolved.
     */
    virtual String selectionSummary() const = 0;

  public:
    /**
     * @brief Fired after the value reported by `selectionSummary()` changes.
     *
     * @details
     * - Fired once after any selection, active-domain or content change that changes the displayed summary.
     * - Carries no payload: handlers re-read `selectionSummary()`.
     */
    Event<SelectionSummary, EventArgs> selectionSummaryChanged;
};

VN_APPFWGUI_NS_END
