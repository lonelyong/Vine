#include "RobotStudioBackstage.hpp"

#include <memory>
#include <utility>
#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/CommandArguments.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/CommandItems.hpp>
#include <vine/appfw/gui/Icon.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>
#include <robotstudio/kit/DeviceKinds.hpp>

#include "ProductText.hpp"

namespace robotstudio
{

namespace
{

/// The provider id the pages carry, so one removePages() withdraws exactly this product's contribution.
constexpr const char8_t* kProvider = u8"robotstudio";

/**
 * @brief Appends the New page's entries: one per buildable device kind, then the empty scene.
 *
 * @details
 * - THE ENTRIES COME FROM THE CATALOGUE (`kit::deviceKinds()`), so a kind the product can build is one row in the
 *   kit and one entry here, with nothing else to edit (`G9`, `2.23`). The kit carries no UI text, so the label is the
 *   product's one word for a kind (`deviceKindText`) and the icon states that the entry creates a DEVICE rather than
 *   a scene.
 * - AN ENTRY IS ONE CALL: it binds `create_device` together with the kind it means, so a click creates that kind
 *   without a form. The same command still opens its declared form when it is invoked from the palette.
 *
 * @param page  Page that receives the entries; it does not own them.
 * @param policy Product command policy.
 * @param items Receives the entries, so they outlive the page's widget.
 */
void addNewEntries(vn::appfw::gui::BackstagePage& page, const vn::appfw::CommandPolicy& policy,
                   std::vector<std::unique_ptr<vn::appfw::gui::RibbonAction>>& items)
{
    using vn::appfw::gui::Icon;
    using vn::appfw::gui::RibbonAction;

    if (policy.isShown(u8"create_device")) {
        for (const robotstudio::kit::DeviceKindInfo& row : robotstudio::kit::deviceKinds()) {
            const vn::String title = commandText(deviceKindText(row.kind));
            if (title.empty()) {
                continue; // a kind with no word is not offered rather than shown blank; a test keeps that from happening
            }
            auto item = std::make_unique<RibbonAction>();
            item->setText(title);
            item->setIcon(Icon(u8":/robotstudio/icons/device.svg"));
            item->setCommand(u8"create_device",
                             vn::appfw::CommandArguments::fromValues(
                               { { vn::String(u8"kind"), vn::appfw::CommandValue(row.id) } }));
            page.addItem(item.get());
            items.push_back(std::move(item));
        }
    }
    if (policy.isShown(u8"create_scene")) {
        auto item = std::make_unique<RibbonAction>();
        item->setText(vn::appfw::translate("robotstudio", "Workcell"));
        item->setIcon(Icon(u8":/robotstudio/icons/workcell.svg"));
        item->setCommand(u8"create_scene");
        page.addItem(item.get());
        items.push_back(std::move(item));
    }
}

} // namespace

RobotStudioBackstage installRobotStudioBackstage(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy)
{
    RobotStudioBackstage pages;
    auto*                 backstage = window.backstage();
    if (backstage == nullptr) {
        return pages;
    }

    // A PAGE EXISTS TO HOLD ITS ENTRIES: they are created first, and a page whose commands the product does not show
    // is never added, for the same reason the ribbon builds no button for them (appfw-command-binding.md §2.8).
    auto new_page = std::make_unique<vn::appfw::gui::BackstagePage>();
    new_page->setId(u8"robotstudio.backstage.new");
    new_page->setTitle(vn::appfw::translate("robotstudio", "New"));
    new_page->setRole(vn::appfw::gui::BackstagePageRole::New);
    new_page->setProvider(vn::String(kProvider));
    new_page->setIcon(vn::appfw::gui::Icon(u8":/robotstudio/icons/new.svg"));
    addNewEntries(*new_page, policy, pages.new_items);
    if (!pages.new_items.empty()) {
        backstage->addPage(new_page.get());
        pages.new_page = std::move(new_page);
    }

    auto open_page = std::make_unique<vn::appfw::gui::BackstagePage>();
    open_page->setId(u8"robotstudio.backstage.open");
    open_page->setTitle(vn::appfw::translate("robotstudio", "Open"));
    open_page->setRole(vn::appfw::gui::BackstagePageRole::Open);
    open_page->setProvider(vn::String(kProvider));
    open_page->setIcon(vn::appfw::gui::Icon(u8":/robotstudio/icons/open.svg"));

    pages.device_item.reset(vn::appfw::gui::addBackstageCommand(*open_page, vn::appfw::translate("robotstudio", "Device"),
                                                                u8":/robotstudio/icons/device.svg", u8"open_device",
                                                                policy));
    pages.scene_item.reset(vn::appfw::gui::addBackstageCommand(*open_page, vn::appfw::translate("robotstudio", "Workcell"),
                                                               u8":/robotstudio/icons/workcell.svg", u8"open_scene",
                                                               policy));

    if (pages.device_item != nullptr || pages.scene_item != nullptr) {
        pages.open = std::move(open_page);
        backstage->addPage(pages.open.get());
    }

    // THE WRITE HALF OF THE LIFETIME: the commands are the shell's (`save_document` / `save_document_as` act on
    // whatever document the dispatch resolved), but the PROMISE "this document can be written" belongs to this
    // product - only its types declare a save format - so its own Backstage is where a write is offered (`2.32`).
    // The role puts the page after Open without stating a position, so the file surface reads New -> Open -> Save
    // next to the shell's Plugins / Help pages whatever the load order is (`appfw-backstage.md` 2.9).
    auto save_page = std::make_unique<vn::appfw::gui::BackstagePage>();
    save_page->setId(u8"robotstudio.backstage.save");
    save_page->setTitle(vn::appfw::translate("robotstudio", "Save"));
    save_page->setRole(vn::appfw::gui::BackstagePageRole::Save);
    save_page->setProvider(vn::String(kProvider));
    save_page->setIcon(vn::appfw::gui::Icon(u8":/robotstudio/icons/save.svg"));
    const vn::String save_text    = vn::appfw::translate("robotstudio", "Save");
    const vn::String save_as_text = vn::appfw::translate("robotstudio", "Save as…");
    pages.save_item.reset(vn::appfw::gui::addBackstageCommand(*save_page, save_text, u8":/robotstudio/icons/save.svg",
                                                              u8"save_document", policy));
    pages.save_as_item.reset(vn::appfw::gui::addBackstageCommand(*save_page, save_as_text,
                                                                 u8":/robotstudio/icons/save_as.svg",
                                                                 u8"save_document_as", policy));
    if (pages.save_item != nullptr || pages.save_as_item != nullptr) {
        pages.save = std::move(save_page);
        backstage->addPage(pages.save.get());
    }

    return pages;
}

void removeRobotStudioBackstage(vn::appfw::gui::MainWindow& window, RobotStudioBackstage& pages)
{
    if (auto* backstage = window.backstage(); backstage != nullptr) {
        static_cast<void>(backstage->removePages(vn::String(kProvider)));
    }
    pages.new_page.reset();
    pages.new_items.clear();
    pages.open.reset();
    pages.device_item.reset();
    pages.scene_item.reset();
    pages.save.reset();
    pages.save_item.reset();
    pages.save_as_item.reset();
}

} // namespace robotstudio
