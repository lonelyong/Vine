#include "MeshStudioBackstage.hpp"

#include <memory>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

namespace vn::meshstudio
{

namespace
{

/// The provider id both pages carry, so one removePages() withdraws exactly this product's contribution.
constexpr const char8_t* kProvider = u8"meshstudio";

} // namespace

MeshStudioBackstage installMeshStudioBackstage(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy)
{
    MeshStudioBackstage pages;
    auto*               backstage = window.backstage();
    if (backstage == nullptr) {
        return pages;
    }

    // A PAGE EXISTS TO HOLD ITS ENTRY: the entry is created first, and a page whose command the product does not show is
    // never added, for the same reason the ribbon builds no button for it (appfw-command-binding.md §2.8). The entry is
    // a RibbonAction for the same reason a ribbon button is: the command name is the identity, and the registry answers
    // enablement, tooltip and click.
    auto open_page = std::make_unique<vn::appfw::gui::BackstagePage>();
    open_page->setId(u8"meshstudio.backstage.open");
    open_page->setTitle(vn::appfw::translate("meshstudio", "Open"));
    open_page->setRole(vn::appfw::gui::BackstagePageRole::Open);
    open_page->setProvider(vn::String(kProvider));
    open_page->setIcon(vn::appfw::gui::Icon(u8":/meshstudio/icons/open.svg"));
    if (auto* item = vn::appfw::gui::addBackstageCommand(*open_page, vn::appfw::translate("meshstudio", "Open"),
                                                         u8":/meshstudio/icons/open.svg", u8"open_mesh_file", policy)) {
        pages.open_item.reset(item);
        pages.open = std::move(open_page);
        backstage->addPage(pages.open.get());
    }

    auto export_page = std::make_unique<vn::appfw::gui::BackstagePage>();
    export_page->setId(u8"meshstudio.backstage.export");
    export_page->setTitle(vn::appfw::translate("meshstudio", "Export"));
    export_page->setRole(vn::appfw::gui::BackstagePageRole::Export);
    export_page->setProvider(vn::String(kProvider));
    export_page->setIcon(vn::appfw::gui::Icon(u8":/meshstudio/icons/export.svg"));
    if (auto* item = vn::appfw::gui::addBackstageCommand(*export_page, vn::appfw::translate("meshstudio", "Export"),
                                                         u8":/meshstudio/icons/export.svg", u8"export", policy)) {
        pages.export_item.reset(item);
        pages.export_page = std::move(export_page);
        backstage->addPage(pages.export_page.get());
    }

    return pages;
}

void removeMeshStudioBackstage(vn::appfw::gui::MainWindow& window, MeshStudioBackstage& pages)
{
    if (auto* backstage = window.backstage(); backstage != nullptr) {
        static_cast<void>(backstage->removePages(vn::String(kProvider)));
    }
    // Pages first: their widgets may still refer to the actions; the actions go once the widgets are gone.
    pages.open.reset();
    pages.export_page.reset();
    pages.open_item.reset();
    pages.export_item.reset();
}

} // namespace vn::meshstudio
