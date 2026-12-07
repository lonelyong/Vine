#include <vine/appfw/gui/DockPanelToggles.hpp>

#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>

VN_APPFWGUI_NS_BEGIN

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

        // The panel owns the three-state rule (`toggleVisibility()`); this object owns only the surface. The click
        // subscription lives in the button's own signal, so it cannot outlive the button.
        button->clicked.connect([panel](RibbonButton&, EventArgs&) { panel->toggleVisibility(); }).detach();

        // The check state has ONE owner: the panel announces every transition it makes - including its own close
        // button - and this subscription mirrors it. Setting it here as well would be a second answer that can
        // disagree with the window.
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
