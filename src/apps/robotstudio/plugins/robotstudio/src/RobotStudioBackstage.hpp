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

namespace robotstudio
{

/**
 * @brief Owners of the product's Backstage page and its command-bound entries.
 */
struct RobotStudioBackstage {
    std::unique_ptr<vn::appfw::gui::BackstagePage> open;        ///< Page with role Open.
    std::unique_ptr<vn::appfw::gui::RibbonAction>   device_item; ///< `open_device`.
    std::unique_ptr<vn::appfw::gui::RibbonAction>   scene_item;  ///< `open_scene`.
};

/**
 * @brief Adds the Open page with the two open commands.
 *
 * @param window Main window whose Backstage receives the page.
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
