// The shell's Backstage "Recent" page: one command item per reopenable recent document, rebuilt when the list
// changes, and no page left with nothing in it. The cases drive the shell's own RecentPage against the process's
// shared recent-documents service (the test_gui environment's one GuiApplication).

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/RecentDocuments.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

#include "RecentPage.hpp"

namespace guifw = vn::appfw::gui;

namespace
{

/// A document type only this case's entries carry, so the shared service's opener registry has one owner here.
constexpr char8_t kTestType[] = u8"recent_page_test_model";

/// The page's id (what a surface looks the page up by).
constexpr char8_t kRecentPageId[] = u8"vine.backstage.recent";

/**
 * @brief One recent entry for a file source: what RecentDocuments::remember() records.
 */
vn::appfw::RecentDocument fileEntry(const vn::String& name, const vn::String& type_id = kTestType)
{
    vn::appfw::RecentDocument entry;
    entry.source  = vn::appfw::fileSource(std::filesystem::path(name.as_std_u8str()));
    entry.type_id = type_id;
    entry.title   = name;
    return entry;
}

/**
 * @brief Restores the shared recent-documents list and the page's opener state when the case ends.
 */
struct RecentStateRestore {
    ~RecentStateRestore()
    {
        if (auto* app = vn::appfw::Application::current(); app != nullptr) {
            if (auto* recent = app->recentDocuments(); recent != nullptr) {
                recent->clear();
            }
        }
    }
};

} // namespace

TEST(RecentPageTest, OneItemPerReopenableEntryAndAnEmptyListIsNoPage)
{
    auto* app    = vn::appfw::Application::current();
    auto* recent = app != nullptr ? app->recentDocuments() : nullptr;
    ASSERT_NE(recent, nullptr);

    recent->clear();
    RecentStateRestore restore;

    ASSERT_TRUE(recent->registerOpener(kTestType, u8"open_mesh", u8"input"));

    auto  wnd       = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    // What a product contributes: an Open page the Recent page is placed after by role.
    auto open_page = std::make_unique<guifw::BackstagePage>();
    open_page->setId(u8"recent_page_test.open");
    open_page->setRole(guifw::BackstagePageRole::Open);
    open_page->setProvider(u8"recent_page_test_product");
    ASSERT_TRUE(backstage->addPage(open_page.get()));

    vn::app_shell::RecentPage page;
    page.install(*wnd, vn::appfw::CommandPolicy{});
    EXPECT_EQ(backstage->findPage(kRecentPageId), nullptr) << "a list with nothing reopenable is no page";

    // An entry whose type no opener was registered for is not offered.
    recent->remember(fileEntry(u8"unknown.stl", u8"recent_page_test_unregistered"));
    EXPECT_EQ(backstage->findPage(kRecentPageId), nullptr);

    // The first reopenable entry brings the page up, with one command item bound to the registered opener.
    recent->remember(fileEntry(u8"a.stl"));
    guifw::BackstagePage* recent_page = backstage->findPage(kRecentPageId);
    ASSERT_NE(recent_page, nullptr);
    ASSERT_EQ(recent_page->numItems(), 1);
    guifw::RibbonAction* item = recent_page->itemAt(0);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->text(), u8"a.stl");
    EXPECT_EQ(item->command(), u8"open_mesh");
    ASSERT_TRUE(item->arguments().value<vn::String>(u8"input").has_value());
    EXPECT_EQ(*item->arguments().value<vn::String>(u8"input"), u8"a.stl");

    // The page sits after the product's Open page.
    const int open_index = [backstage, &open_page] {
        for (int index = 0; index < backstage->numPages(); ++index) {
            if (backstage->pageAt(index) == open_page.get()) {
                return index;
            }
        }
        return -1;
    }();
    const int recent_index = [backstage, recent_page] {
        for (int index = 0; index < backstage->numPages(); ++index) {
            if (backstage->pageAt(index) == recent_page) {
                return index;
            }
        }
        return -1;
    }();
    ASSERT_GE(open_index, 0);
    EXPECT_EQ(recent_index, open_index + 1);

    // A second entry rebuilds the page: both rows, the newest first.
    recent->remember(fileEntry(u8"b.stl"));
    recent_page = backstage->findPage(kRecentPageId);
    ASSERT_NE(recent_page, nullptr);
    ASSERT_EQ(recent_page->numItems(), 2);
    EXPECT_EQ(recent_page->itemAt(0)->text(), u8"b.stl");
    EXPECT_EQ(recent_page->itemAt(1)->text(), u8"a.stl");

    // A product that hides the open command gets no rows for its entries (the policy rule the catalogue helpers use).
    vn::appfw::CommandPolicy hiding;
    hiding.hidden = { vn::String(u8"open_mesh") };
    page.install(*wnd, hiding);
    EXPECT_EQ(backstage->findPage(kRecentPageId), nullptr) << "every entry's command is hidden: no page";

    page.install(*wnd, vn::appfw::CommandPolicy{});
    ASSERT_NE(backstage->findPage(kRecentPageId), nullptr);

    // The page leaves when the list has nothing reopenable left.
    recent->clear();
    EXPECT_EQ(backstage->findPage(kRecentPageId), nullptr);
}
