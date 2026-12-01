#include "MeshStudioBackstage.hpp"

#include <vine/String.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

namespace vn::meshstudio
{

namespace
{

/// The provider id both pages carry, so one removePages() withdraws exactly this product's contribution.
constexpr const char8_t* kProvider = u8"meshstudio";

/**
 * @brief Adds one command-bound entry to a Backstage page.
 *
 * @details The entry is a RibbonAction for the same reason a ribbon button is: the command name is the identity, and
 *          the registry answers enablement, tooltip and click. Nothing here duplicates a command's state.
 *
 * @param text    Entry label (already translated).
 * @param icon    Icon resource path.
 * @param command Registered command name.
 * @return The entry, owned by the caller because the page does not take it.
 */
std::unique_ptr<vn::appfw::gui::RibbonAction> makeCommandEntry(const vn::String& text,
                                                               const char8_t* icon,
                                                               const char8_t* command)
{
    auto item = std::make_unique<vn::appfw::gui::RibbonAction>();
    item->setText(text);
    item->setIcon(vn::appfw::gui::Icon(vn::String(icon)));
    item->setCommand(vn::String(command));
    return item;
}

} // namespace

MeshStudioBackstage installMeshStudioBackstage(vn::appfw::gui::MainWindow& window)
{
    MeshStudioBackstage pages;
    auto*               backstage = window.backstage();
    if (backstage == nullptr) {
        return pages;
    }

    pages.open = std::make_unique<vn::appfw::gui::BackstagePage>();
    pages.open->setId(u8"meshstudio.backstage.open");
    pages.open->setTitle(vn::appfw::translate("meshstudio", "Open"));
    pages.open->setRole(vn::appfw::gui::BackstagePageRole::Open);
    pages.open->setProvider(vn::String(kProvider));
    pages.open->setIcon(vn::appfw::gui::Icon(u8":/meshstudio/icons/open.svg"));
    pages.open_item = makeCommandEntry(vn::appfw::translate("meshstudio", "Open"), u8":/meshstudio/icons/open.svg", u8"open_mesh_file");
    pages.open->addItem(pages.open_item.get());

    pages.export_page = std::make_unique<vn::appfw::gui::BackstagePage>();
    pages.export_page->setId(u8"meshstudio.backstage.export");
    pages.export_page->setTitle(vn::appfw::translate("meshstudio", "Export"));
    pages.export_page->setRole(vn::appfw::gui::BackstagePageRole::Export);
    pages.export_page->setProvider(vn::String(kProvider));
    pages.export_page->setIcon(vn::appfw::gui::Icon(u8":/meshstudio/icons/export.svg"));
    pages.export_item = makeCommandEntry(vn::appfw::translate("meshstudio", "Export"), u8":/meshstudio/icons/export.svg", u8"export");
    pages.export_page->addItem(pages.export_item.get());

    backstage->addPage(pages.open.get());
    backstage->addPage(pages.export_page.get());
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
