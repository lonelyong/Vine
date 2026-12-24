#include "RecentPage.hpp"

#include <optional>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/DocumentFileFlow.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/RecentDocuments.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/BackstagePlacement.hpp>
#include <vine/appfw/gui/Gui.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

namespace vn::app_shell
{

namespace
{

/// Page id: one Recent page, whatever the list's state.
constexpr char8_t kPageId[] = u8"vine.backstage.recent";

/// Provider id the page carries: a rebuild withdraws exactly this page, not the shell's other Backstage pages.
constexpr char8_t kProvider[] = u8"app_shell.recent";

/// The page's and its entries' icon (one document shape for a document the user opened).
constexpr char8_t kIcon[] = u8":/icons/recent.svg";

/**
 * @brief Whether a placement result means the page was added: exactly, by fallback, or clamped before a terminal page.
 *
 * @param result Result the Backstage returned for the placement.
 * @return true when the page is in the Backstage.
 */
bool wasAdded(const vn::appfw::gui::BackstagePlaceResult& result)
{
    return result.status == vn::appfw::gui::BackstagePlaceStatus::Placed ||
           result.status == vn::appfw::gui::BackstagePlaceStatus::PlacedByFallback ||
           result.status == vn::appfw::gui::BackstagePlaceStatus::ClampedBeforeTerminal;
}

} // namespace

RecentPage::RecentPage() = default;

RecentPage::~RecentPage()
{
    uninstall();
}

void RecentPage::install(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy)
{
    uninstall();

    auto* app    = vn::appfw::Application::current();
    auto* recent = app != nullptr ? app->recentDocuments() : nullptr;
    if (recent == nullptr || window.backstage() == nullptr) {
        return;
    }

    policy_ = policy;

    // The list changes while the application runs (an opened document, a save-as, an opener registered at load), so
    // the page follows it instead of freezing the list's first shape.
    changed_ = recent->changed.connect([this](vn::appfw::RecentDocuments&, vn::EventArgs&) { rebuild(); });

    rebuild();
}

void RecentPage::uninstall()
{
    changed_.disconnect();
    withdraw();
}

void RecentPage::withdraw()
{
    if (page_ == nullptr) {
        return;
    }

    if (auto* window = vn::appfw::gui::MainWindow::current(); window != nullptr) {
        if (auto* backstage = window->backstage(); backstage != nullptr) {
            backstage->removePages(kProvider);
        }
    }
    // The page does not own its items, so they go with the page here: the rows' buttons pointed at them.
    page_.reset();
    items_.clear();
}

void RecentPage::rebuild()
{
    withdraw();

    auto* app       = vn::appfw::Application::current();
    auto* recent    = app != nullptr ? app->recentDocuments() : nullptr;
    auto* window    = vn::appfw::gui::MainWindow::current();
    auto* backstage = window != nullptr ? window->backstage() : nullptr;
    if (recent == nullptr || backstage == nullptr) {
        return;
    }

    // Build first, add last: a page left with no reopenable entry is never added.
    auto page = std::make_unique<vn::appfw::gui::BackstagePage>();
    page->setId(kPageId);
    page->setTitle(vn::appfw::translate("app_shell", "Recent"));
    page->setProvider(vn::String(kProvider));
    page->setIcon(vn::appfw::gui::Icon(kIcon));

    std::vector<std::unique_ptr<vn::appfw::gui::RibbonAction>> items;
    auto*                                                      documents = app->documentManager();
    for (const vn::appfw::RecentDocument& entry : recent->entries()) {
        const std::optional<vn::appfw::RecentReopen> reopen = recent->reopenFor(entry);
        if (!reopen.has_value() || documents == nullptr) {
            continue;
        }
        // The page lists a row only when the flow resolves the request - the same resolver open_document asks, so
        // the page never offers a click that would refuse.
        if (!vn::appfw::DocumentFileFlow::readerForOpen(*documents, reopen->source, reopen->type_id, reopen->format)
               .has_value()) {
            continue;
        }
        if (!policy_.isShown(u8"open_document")) {
            continue;
        }
        auto item = std::make_unique<vn::appfw::gui::RibbonAction>();
        item->setText(entry.title.empty() ? entry.source.address : entry.title);
        item->setIcon(vn::appfw::gui::Icon(kIcon));
        std::vector<std::pair<vn::String, vn::appfw::CommandValue>> values;
        values.emplace_back(vn::String(u8"type"), vn::appfw::CommandValue(reopen->type_id));
        // The recorded format reproduces how the document was opened; an entry with none (older builds) resolves the
        // source by its file suffix, exactly as open_document would.
        if (!reopen->format.empty()) {
            values.emplace_back(vn::String(u8"format"), vn::appfw::CommandValue(reopen->format));
        }
        values.emplace_back(vn::String(u8"input"), vn::appfw::CommandValue(vn::appfw::sourceText(reopen->source)));
        item->setCommand(u8"open_document", vn::appfw::CommandArguments::fromValues(std::move(values)));
        page->addItem(item.get());
        items.push_back(std::move(item));
    }
    if (items.empty()) {
        return;
    }

    const vn::appfw::gui::BackstagePlaceResult placed =
      backstage->addPage(page.get(), vn::appfw::gui::BackstagePlacement::after(vn::appfw::gui::BackstagePageRole::Open));
    if (!wasAdded(placed)) {
        return; // the page and its items are released with this scope
    }

    page_  = std::move(page);
    items_ = std::move(items);
}

} // namespace vn::app_shell
