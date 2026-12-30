#include "MeshStudioBackstage.hpp"

#include <memory>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

namespace meshstudio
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

    // A PAGE EXISTS TO HOLD ITS ENTRIES: they are created first, and a page whose commands the product does not show
    // is never added, for the same reason the ribbon builds no button for them (appfw-command-binding.md §2.8). The
    // entries are RibbonActions for the same reason a ribbon button is: the command name is the identity, and the
    // registry answers enablement, tooltip and click.
    auto export_page = std::make_unique<vn::appfw::gui::BackstagePage>();
    export_page->setId(u8"meshstudio.backstage.export");
    export_page->setTitle(vn::appfw::translate("meshstudio", "Export"));
    export_page->setRole(vn::appfw::gui::BackstagePageRole::Export);
    export_page->setProvider(vn::String(kProvider));
    export_page->setIcon(vn::appfw::gui::Icon(u8":/meshstudio/icons/export.svg"));
    if (auto* item = vn::appfw::gui::addBackstageCommand(*export_page, vn::appfw::translate("meshstudio", "Export…"),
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
    pages.export_page.reset();
    pages.export_item.reset();
}

} // namespace meshstudio
