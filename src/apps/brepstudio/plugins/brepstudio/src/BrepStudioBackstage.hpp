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

namespace brepstudio
{

/**
 * @brief Owners of BrepStudio's Backstage pages, held by the plugin that contributed them.
 *
 * @details
 * - `Backstage::addPage()` takes ownership of a page's widget but not of the `BackstagePage` wrapper; the contributor
 *   keeps the wrapper and withdraws it on unload. `BackstagePage::addItem()` does not take ownership of its entries
 *   either, so the actions are owned here as well. The page is added once and removed as a group by provider id.
 * - The Open page is the shell's: app_shell builds it from the `brep` type's readable formats. This product
 *   contributes only the Export page, whose entry binds `export_mesh`.
 */
struct BrepStudioBackstage {
    std::unique_ptr<vn::appfw::gui::BackstagePage> export_page; ///< Page with role Export, holding `export_mesh`.
    std::unique_ptr<vn::appfw::gui::RibbonAction>   export_item; ///< Command-bound entry on the Export page.
};

/**
 * @brief Adds BrepStudio's Export page to the shell's Backstage.
 *
 * @details
 * - The Export page is contributed by `brepstudio` and withdrawn by that provider id on unload, so a reload cannot
 *   leave an entry pointing at a command the plugin no longer owns.
 * - The entry is a command-bound `RibbonAction`, so its enabled state, tooltip and click come from the command
 *   registry. A host with no Backstage gets empty owners; a command the product policy hides gets no page.
 *
 * @param window Main window whose Backstage receives the page.
 * @param policy Product command policy (see AppConfig::commands).
 * @return Owners of the page that was added; empty when the window has no Backstage or the command is hidden.
 */
BrepStudioBackstage installBrepStudioBackstage(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy);

/**
 * @brief Withdraws BrepStudio's Backstage pages and releases their owners.
 *
 * @param window Main window whose Backstage is to lose the pages; it may already be gone at teardown.
 * @param pages  Owners returned by installBrepStudioBackstage().
 */
void removeBrepStudioBackstage(vn::appfw::gui::MainWindow& window, BrepStudioBackstage& pages);

} // namespace brepstudio
