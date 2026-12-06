#include "RobotStudioBackstage.hpp"

#include <memory>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

namespace robotstudio
{

namespace
{

/// The provider id the page carries, so one removePages() withdraws exactly this product's contribution.
constexpr const char8_t* kProvider = u8"robotstudio";

} // namespace

RobotStudioBackstage installRobotStudioBackstage(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy)
{
    RobotStudioBackstage pages;
    auto*                 backstage = window.backstage();
    if (backstage == nullptr) {
        return pages;
    }

    auto open_page = std::make_unique<vn::appfw::gui::BackstagePage>();
    open_page->setId(u8"robotstudio.backstage.open");
    open_page->setTitle(vn::appfw::translate("robotstudio", "Open"));
    open_page->setRole(vn::appfw::gui::BackstagePageRole::Open);
    open_page->setProvider(vn::String(kProvider));
    open_page->setIcon(vn::appfw::gui::Icon(u8""));

    pages.device_item.reset(vn::appfw::gui::addBackstageCommand(*open_page, vn::appfw::translate("robotstudio", "Device"),
                                                                u8"", u8"open_device", policy));
    pages.scene_item.reset(vn::appfw::gui::addBackstageCommand(*open_page, vn::appfw::translate("robotstudio", "Workcell"),
                                                               u8"", u8"open_scene", policy));

    if (pages.device_item != nullptr || pages.scene_item != nullptr) {
        pages.open = std::move(open_page);
        backstage->addPage(pages.open.get());
    }

    return pages;
}

void removeRobotStudioBackstage(vn::appfw::gui::MainWindow& window, RobotStudioBackstage& pages)
{
    if (auto* backstage = window.backstage(); backstage != nullptr) {
        static_cast<void>(backstage->removePages(vn::String(kProvider)));
    }
    pages.open.reset();
    pages.device_item.reset();
    pages.scene_item.reset();
}

} // namespace robotstudio
