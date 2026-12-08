#pragma once

#include <memory>
#include <vector>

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

namespace robotstudio
{

/**
 * @brief Owners of the product's Backstage pages and their command-bound entries.
 */
struct RobotStudioBackstage {
    std::unique_ptr<vn::appfw::gui::BackstagePage>              new_page;  ///< Page with role New.
    std::vector<std::unique_ptr<vn::appfw::gui::RibbonAction>>  new_items; ///< `create_device` per kind, then `create_scene`.
    std::unique_ptr<vn::appfw::gui::BackstagePage>              open;      ///< Page with role Open.
    std::unique_ptr<vn::appfw::gui::RibbonAction>               device_item; ///< `open_device`.
    std::unique_ptr<vn::appfw::gui::RibbonAction>               scene_item;  ///< `open_scene`.
};

/**
 * @brief Adds the New page (one entry per buildable kind, then the empty scene) and the Open page.
 *
 * @details
 * - CREATING A DOCUMENT IS A FILE-LIKE DECISION, so it lives where opening one does: the Backstage, not a ribbon
 *   button (`3.20`). The entries come from `kit::deviceKinds()`, so a kind the product can build is one row in the
 *   kit and one entry here, with nothing else to edit (`G9`, `2.23`).
 * - An entry is one call: it binds `create_device` with the kind it means (or `create_scene`), so a click creates
 *   that document without a form. The commands still open their declared forms when invoked from the palette.
 * - The entries obey the command policy exactly like a ribbon button: a hidden command contributes no entry, and a
 *   page with no entry is not added (`2.8`).
 *
 * @param window Main window whose Backstage receives the pages.
 * @param policy Product command policy.
 * @return Owners of what was added; empty when the window has no Backstage.
 */
RobotStudioBackstage installRobotStudioBackstage(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy);

/**
 * @brief Withdraws the product's pages and releases its entries.
 *
 * @param window Main window the page was added to.
 * @param pages  Owners returned by installRobotStudioBackstage().
 */
void removeRobotStudioBackstage(vn::appfw::gui::MainWindow& window, RobotStudioBackstage& pages);

} // namespace robotstudio
