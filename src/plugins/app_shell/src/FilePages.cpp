#include "FilePages.hpp"

#include <array>
#include <utility>

#include <vine/String.hpp>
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

    // ONE OPEN ENTRY, FILE-FIRST: the suffix selects the format and its type (registration refuses a suffix another
    // type claims), so the page does not ask the user to name a type before picking a file. The entry states no
    // values; the command (and the GUI's `OpenDocumentForm`) asks for the file.
    const bool any_open = !vn::appfw::DocumentFileFlow::openFilters(*documents_).empty();
    if (any_open) {
        const std::array<vn::appfw::gui::BackstageCommandEntry, 1> open_entries = {
            vn::appfw::gui::BackstageCommandEntry{ vn::appfw::translate("app_shell", "Open…"),
                                                   vn::appfw::gui::Icon(kOpenIcon), u8"open_document", {} },
        };
        vn::appfw::gui::BackstageCommandPage built = vn::appfw::gui::buildBackstageCommandPage(
          kOpenPageId, vn::appfw::translate("app_shell", "Open"), vn::appfw::gui::Icon(kOpenIcon),
          vn::appfw::gui::BackstagePageRole::Open, kProvider, open_entries, policy_);
        if (built.page != nullptr && backstage->addPage(built.page.get())) {
            open_page_  = std::move(built.page);
            open_items_ = std::move(built.items);
        }
    }

    bool any_save = false;
    for (const vn::appfw::DocumentTypeInfo& type : documents_->types()) {
        any_save = any_save || type.can_save;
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
