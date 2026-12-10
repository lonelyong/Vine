#pragma once

#include <memory>
#include <vector>

namespace vn::appfw
{

struct CommandPolicy;

} // namespace vn::appfw

namespace vn::appfw::gui
{

class DockPanel;
class DockPanelToggles;
class MainWindow;

} // namespace vn::appfw::gui

namespace robotstudio
{

/**
 * @brief The product's panels, one list per subject they show.
 *
 * @details
 * - A panel's subject is the document (`2.26`), and the panels do not share one: Properties reports the open
 *   document itself, Link List / Link Information / Materials / Device Information show ONE DEVICE (a device
 *   document's definition, or a scene's selected instance), and the Scene Object Tree and Teaching are the scene's -
 *   its objects, its motion. The View page states that as three groups, so a band names what its buttons show
 *   (`2.32`, `G12`).
 * - The grouping is stated where each panel is named - the plugin - because it is the PANEL's own subject: a document
 *   type does not decide it, since five of the eight panels show content for a device document AND a scene (`2.26`
 *   boundary).
 * - A list may hold a null panel: docking refuses a taken id or a window without a dock area, and a group whose
 *   panels all failed is not added.
 */
struct PanelGroups {
    std::vector<vn::appfw::gui::DockPanel*> document; ///< Properties: the open document itself.
    std::vector<vn::appfw::gui::DockPanel*> device;   ///< Link List, Link Information, Materials: one device.
    std::vector<vn::appfw::gui::DockPanel*> scene;    ///< Scene Object Tree, Teaching: the scene's objects and motion.
};

/**
 * @brief Adds the product's Edit tab after the shell's Render page and a View page with one toggle per panel.
 *
 * @details
 * - The Edit tab edits an open document (Document / Link / Object); the Link group creates a link and the Object group
 *   imports a device or a rigid object into the open document, because growing what is open is an edit of it and not a
 *   decision about which document exists (`2.32`, `2.38`). Creation has no row to click, so it is here; the verbs that
 *   name an existing link live on the link's own surfaces (`2.40`). The title names that subject rather than the
 *   product: the window's own title says which application this is (`G12`).
 * - THE PANEL TOGGLES GET A PAGE OF THEIR OWN, `robotstudio.tab.view` (title `View`, role `View`), placed after the
 *   editing tab: which docks are open is the window's arrangement, while the shell's page of that name is the RENDER
 *   page (pipeline and shading, `2.39`). One name, one subject.
 * - THE PAGE STATES THE PANEL'S SUBJECT: one group per list in `PanelGroups` (Document / Device / Scene), because a
 *   group names what its entries act on (`2.32`, `2.41`). A group whose panels all failed to dock is not added.
 * - The toggles follow the panes (`DockPanelToggles`), so the caller has to keep the returned owners for as long as
 *   the window lives.
 *
 * @param window Main window whose ribbon receives the tab.
 * @param policy Product command policy; a hidden command gets no button.
 * @param panels The product's docked panels, grouped by the subject each one shows; borrowed.
 * @return One toggle owner per group that was built; empty when no panel was given.
 */
std::vector<std::unique_ptr<vn::appfw::gui::DockPanelToggles>>
installRobotStudioRibbon(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy,
                         const PanelGroups& panels);

} // namespace robotstudio
