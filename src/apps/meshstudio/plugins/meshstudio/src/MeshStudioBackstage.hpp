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

namespace vn::meshstudio
{

/**
 * @brief Owners of the product's Backstage pages, held by the plugin that contributed them.
 *
 * @details `Backstage::addPage()` takes ownership of a page's widget but not of the `BackstagePage` wrapper: the
 *          contributor keeps the wrapper and withdraws it on unload. `BackstagePage::addItem()` does not take ownership
 *          of its entries either, so the actions are owned here as well. The pages are added once and removed as a
 *          group by provider id; the actions outlive the page widgets, which is what their contract requires.
 */
struct MeshStudioBackstage {
    std::unique_ptr<vn::appfw::gui::BackstagePage> open;         ///< Page with role Open, holding `open_mesh` and `reload_document`.
    std::unique_ptr<vn::appfw::gui::BackstagePage> export_page;  ///< Page with role Export, holding `export`.
    std::unique_ptr<vn::appfw::gui::RibbonAction>   open_item;    ///< Command-bound `open_mesh` entry on the Open page.
    std::unique_ptr<vn::appfw::gui::RibbonAction>   reload_item;  ///< Command-bound `reload_document` entry on the Open page.
    std::unique_ptr<vn::appfw::gui::RibbonAction>   export_item;  ///< Command-bound entry on the Export page.
};

/**
 * @brief Adds the product's Open and Export pages to the shell's Backstage.
 *
 * @details
 * - Both pages are contributed by `meshstudio` and are withdrawn by that provider id on unload, so a reload cannot
 *   leave entries pointing at commands the plugin no longer owns.
 * - Each entry is a command-bound `RibbonAction`, so its enabled state, tooltip and click come from the command
 *   registry - the same source a ribbon button uses. The file commands therefore keep one identity on both surfaces.
 * - The Open page carries the read side of the file pair: opening a file, and re-reading the file this document was
 *   opened from (the same page, because both answer "where does the content come from"; the Export page is the write
 *   side, `meshstudio-reload.md` 2.6).
 * - A host with no Backstage (a window built by a different shell) gets empty owners: no page is created for a
 *   navigation surface that does not exist.
 * - A command the product does not show gets no page: a page exists to hold its entry, and the product's command
 *   policy (`AppConfig::commands`) decides the surface.
 *
 * @param window Main window whose Backstage receives the pages.
 * @param policy Product command policy (see AppConfig::commands).
 * @return Owners of the pages that were added; empty when the window has no Backstage.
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

} // namespace vn::meshstudio
