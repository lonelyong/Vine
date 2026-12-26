#include "BrepStudioBackstage.hpp"

#include <memory>

#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

namespace brepstudio
{

namespace
{

/// The provider id the page carries, so removePages() withdraws exactly this product's contribution.
constexpr const char8_t* kProvider = u8"brepstudio";

} // namespace

BrepStudioBackstage installBrepStudioBackstage(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy)
{
    BrepStudioBackstage pages;
    auto*               backstage = window.backstage();
    if (backstage == nullptr) {
        return pages;
    }

    auto export_page = std::make_unique<vn::appfw::gui::BackstagePage>();
    export_page->setId(u8"brepstudio.backstage.export");
    export_page->setTitle(vn::appfw::translate("brepstudio", "Export"));
    export_page->setRole(vn::appfw::gui::BackstagePageRole::Export);
    export_page->setProvider(vn::String(kProvider));
    export_page->setIcon(vn::appfw::gui::Icon(u8":/brepstudio/icons/export.svg"));
    if (auto* item = vn::appfw::gui::addBackstageCommand(*export_page, vn::appfw::translate("brepstudio", "Export Mesh"),
                                                         u8":/brepstudio/icons/export.svg", u8"export_mesh", policy)) {
        pages.export_item.reset(item);
        pages.export_page = std::move(export_page);
        backstage->addPage(pages.export_page.get());
    }

    return pages;
}

void removeBrepStudioBackstage(vn::appfw::gui::MainWindow& window, BrepStudioBackstage& pages)
{
    if (auto* backstage = window.backstage(); backstage != nullptr) {
        static_cast<void>(backstage->removePages(vn::String(kProvider)));
    }
    pages.export_page.reset();
    pages.export_item.reset();
}

} // namespace brepstudio
