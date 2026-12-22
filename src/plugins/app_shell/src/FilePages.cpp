#include "FilePages.hpp"

#include <array>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/DocumentFileFlow.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/Gui.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

namespace vn::app_shell
{

namespace
{

/// Page ids: one Open page and one Save page, whatever the registry's state.
constexpr char8_t kOpenPageId[] = u8"vine.backstage.open";
constexpr char8_t kSavePageId[] = u8"vine.backstage.save";

/// Provider id the pages carry: a rebuild withdraws exactly these pages, not the shell's other Backstage pages.
constexpr char8_t kProvider[] = u8"app_shell.files";

/// Page and entry icons (the shell's own resource paths).
constexpr char8_t kOpenIcon[]   = u8":/icons/open.svg";
constexpr char8_t kSaveIcon[]   = u8":/icons/save.svg";
constexpr char8_t kSaveAsIcon[] = u8":/icons/save_as.svg";

} // namespace

FilePages::FilePages() = default;

FilePages::~FilePages()
{
    uninstall();
}

void FilePages::install(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy,
                        vn::appfw::DocumentManager& documents)
{
    uninstall();

    if (window.backstage() == nullptr) {
        return;
    }

    policy_    = policy;
    documents_ = &documents;

    // Types are registered while the application runs (after the shell loaded), so the pages follow the registry
    // instead of freezing its first shape.
    types_changed_ = documents.types_changed.connect([this](vn::appfw::DocumentManager&, vn::EventArgs&) { rebuild(); });

    rebuild();
}

void FilePages::uninstall()
{
    types_changed_.disconnect();
    documents_ = nullptr;
    withdraw();
}

void FilePages::withdraw()
{
    if (open_page_ == nullptr && save_page_ == nullptr) {
        return;
    }

    if (auto* window = vn::appfw::gui::MainWindow::current(); window != nullptr) {
        if (auto* backstage = window->backstage(); backstage != nullptr) {
            backstage->removePages(kProvider);
        }
    }
    // The pages do not own their items, so they go with the pages here: the rows' buttons pointed at them.
    open_page_.reset();
    open_items_.clear();
    save_page_.reset();
    save_items_.clear();
}

void FilePages::rebuild()
{
    withdraw();

    auto* window    = vn::appfw::gui::MainWindow::current();
    auto* backstage = window != nullptr ? window->backstage() : nullptr;
    if (backstage == nullptr || documents_ == nullptr) {
        return;
    }

    const std::vector<vn::appfw::DocumentTypeInfo> types = documents_->types();

    std::vector<vn::appfw::gui::BackstageCommandEntry> open_entries;
    bool                                                any_save = false;
    for (const vn::appfw::DocumentTypeInfo& type : types) {
        // A type's open door is its readable formats with a file suffix; with none there is no Open row.
        if (!vn::appfw::DocumentFileFlow::openFilters(*documents_, type.type_id).empty()) {
            vn::appfw::gui::BackstageCommandEntry entry;
            entry.text    = type.display_name.empty() ? type.type_id : type.display_name;
            entry.icon    = type.icon.empty() ? vn::appfw::gui::Icon(kOpenIcon) : vn::appfw::gui::Icon::fromSvg(type.icon);
            entry.command = u8"open_document_source";
            entry.arguments =
              vn::appfw::CommandArguments::fromValues({ { vn::String(u8"type"), vn::appfw::CommandValue(type.type_id) } });
            open_entries.push_back(std::move(entry));
        }
        any_save = any_save || type.can_save;
    }

    if (!open_entries.empty()) {
        vn::appfw::gui::BackstageCommandPage built = vn::appfw::gui::buildBackstageCommandPage(
          kOpenPageId, vn::appfw::translate("app_shell", "Open"), vn::appfw::gui::Icon(kOpenIcon),
          vn::appfw::gui::BackstagePageRole::Open, kProvider, open_entries, policy_);
        if (built.page != nullptr && backstage->addPage(built.page.get())) {
            open_page_  = std::move(built.page);
            open_items_ = std::move(built.items);
        }
    }

    if (any_save) {
        const std::array<vn::appfw::gui::BackstageCommandEntry, 2> save_entries = {
            vn::appfw::gui::BackstageCommandEntry{ vn::appfw::translate("app_shell", "Save"),
                                                   vn::appfw::gui::Icon(kSaveIcon), u8"save_document", {} },
            vn::appfw::gui::BackstageCommandEntry{ vn::appfw::translate("app_shell", "Save as…"),
                                                   vn::appfw::gui::Icon(kSaveAsIcon), u8"save_document_as", {} },
        };
        vn::appfw::gui::BackstageCommandPage built = vn::appfw::gui::buildBackstageCommandPage(
          kSavePageId, vn::appfw::translate("app_shell", "Save"), vn::appfw::gui::Icon(kSaveIcon),
          vn::appfw::gui::BackstagePageRole::Save, kProvider, save_entries, policy_);
        if (built.page != nullptr && backstage->addPage(built.page.get())) {
            save_page_  = std::move(built.page);
            save_items_ = std::move(built.items);
        }
    }
}

} // namespace vn::app_shell
