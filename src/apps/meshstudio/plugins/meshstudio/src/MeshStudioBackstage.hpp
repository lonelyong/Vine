#pragma once

#include <memory>

#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

namespace vn::appfw
{

struct CommandPolicy;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class MainWindow;

} // namespace vn::appfw::gui

namespace meshstudio
{

/**
 * @brief Owners of the product's Backstage pages, held by the plugin that contributed them.
 *
 * @details `Backstage::addPage()` takes ownership of a page's widget but not of the `BackstagePage` wrapper: the
 *          contributor keeps the wrapper and withdraws it on unload. `BackstagePage::addItem()` does not take ownership
 *          of its entries either, so the actions are owned here as well. The page is added once and removed as a
 *          group by provider id; the action outlives the page widget, which is what its contract requires.
 *
 *          The Open page is the shell's: app_shell builds it from the type's readable formats that have a file suffix
 *          (`appfw-recent.md` F6, `appfw-document-model.md` 2.12). This product contributes only the Export page.
 */
struct MeshStudioBackstage {
    std::unique_ptr<vn::appfw::gui::BackstagePage> export_page;  ///< Page with role Export, holding `export`.
    std::unique_ptr<vn::appfw::gui::RibbonAction>   export_item; ///< Command-bound entry on the Export page.
};

/**
 * @brief Adds the product's Export page to the shell's Backstage.
 *
 * @details
 * - The Export page is contributed by `meshstudio` and is withdrawn by that provider id on unload, so a reload cannot
 *   leave an entry pointing at a command the plugin no longer owns.
 * - The entry is a command-bound `RibbonAction`, so its enabled state, tooltip and click come from the command
 *   registry - the same source a ribbon button uses. The file command therefore keeps one identity on both surfaces.
 * - The Export page is the write side of the file surface; the read side (Open) is the shell's standard Open page,
 *   generated from the type's readable formats.
 * - A host with no Backstage (a window built by a different shell) gets empty owners: no page is created for a
 *   navigation surface that does not exist.
 * - A command the product does not show gets no page: a page exists to hold its entry, and the product's command
 *   policy (`AppConfig::commands`) decides the surface.
 *
 * @param window Main window whose Backstage receives the page.
 * @param policy Product command policy (see AppConfig::commands).
 * @return Owners of the page that was added; empty when the window has no Backstage.
 */
MeshStudioBackstage installMeshStudioBackstage(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy);

/**
 * @brief Withdraws the product's Backstage pages and releases their owners.
 *
 * @details `Backstage::removePages()` gives each page's widget back to its wrapper, so releasing the owners here is
 *          what actually destroys the pages. Pages contributed by another provider are untouched.
 *
 * @param window Main window whose Backstage is to lose the pages; it may already be gone at teardown.
 * @param pages  Owners returned by installMeshStudioBackstage().
 */
void removeMeshStudioBackstage(vn::appfw::gui::MainWindow& window, MeshStudioBackstage& pages);

} // namespace meshstudio
