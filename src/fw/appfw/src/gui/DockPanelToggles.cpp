#include <vine/appfw/gui/DockPanelToggles.hpp>

#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>

VN_APPFWGUI_NS_BEGIN

namespace
{

/**
 * @brief Applies one click of a panel toggle.
 *
 * @details Three states need three answers: a collapsed panel comes back, an auto-hidden one is unpinned (its strip
 * button already exists), and a panel on screen goes away.
 *
 * @param panel Panel the clicked toggle names.
 */
void applyPanelToggle(DockPanel& panel)
{
    if (panel.isPinned()) {
        panel.unpin();
    }
    else if (panel.isOnScreen()) {
        panel.collapse();
    }
    else {
        panel.restore();
    }
}

} // namespace

DockPanelToggles::DockPanelToggles(RibbonGroup& group, std::span<DockPanel* const> panels)
{
    buttons_.reserve(panels.size());
    visibility_.reserve(panels.size());

    for (DockPanel* panel : panels) {
        if (panel == nullptr) {
            continue;
        }

        auto* button = new RibbonButton();
        button->setText(panel->title());
        button->setButtonSize(RibbonItemSize::Large);
        button->setCheckable(true);
        button->setChecked(panel->isOnScreen());

        // The button owns this subscription: it is the button's own event, and the button dies with the ribbon.
        button->clicked
          .connect([panel, button](RibbonButton&, EventArgs&) {
              applyPanelToggle(*panel);
              button->setChecked(panel->isOnScreen());
          })
          .detach();

        // The panel announces what it does on its own - the close button hides it - so a toggle never shows a state the
        // window no longer has.
        visibility_.push_back(panel->visibilityChanged.connect(
          [panel, button](DockPanel&, EventArgs&) { button->setChecked(panel->isOnScreen()); }));

        group.addButton(button);
        buttons_.push_back(button);
    }
}

DockPanelToggles::~DockPanelToggles() = default;

std::span<RibbonButton* const> DockPanelToggles::buttons() const
{
    return buttons_;
}

VN_APPFWGUI_NS_END
