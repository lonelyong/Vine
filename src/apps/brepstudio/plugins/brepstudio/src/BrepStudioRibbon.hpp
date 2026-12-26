#pragma once

#include <vine/appfw/AppConfig.hpp>

namespace vn::appfw::gui
{

class MainWindow;

} // namespace vn::appfw::gui

namespace brepstudio
{

/**
 * @brief Installs BrepStudio's B-Rep ribbon tab: document history/reload and B-rep editing entries.
 *
 * @details
 * - Every button binds a command name through `buildCommandGroup()`, so enabled state, tooltip and click follow the
 *   command registration and product command policy. The tab sits after the shell's View tab and owns no file-open or
 *   save entries (those stay in the shell's Backstage/format flow).
 *
 * @param window Host main window; borrowed.
 * @param policy Product command policy deciding which entries are shown.
 */
void installBrepStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy);

} // namespace brepstudio
