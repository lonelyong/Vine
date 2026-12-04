// The product's Backstage contribution: Open and Export are role-ordered pages whose entries are command bindings,
// and the plugin can withdraw exactly its own pages on unload. The cases call the same installer the plugin calls.

#include <gtest/gtest.h>

#include <memory>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

#include "MeshStudioBackstage.hpp"

namespace guifw = vn::appfw::gui;

namespace
{

/**
 * @brief Logical index of a page in the Backstage, or -1 when it is not there.
 */
int pageIndex(const guifw::Backstage& backstage, const guifw::BackstagePage* page)
{
    for (int index = 0; index < backstage.numPages(); ++index) {
        if (backstage.pageAt(index) == page) {
            return index;
        }
    }
    return -1;
}

} // namespace

TEST(MeshStudioBackstageTest, AddsRoleOrderedPagesWithCommandBoundEntries)
{
    auto wnd = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    auto pages = vn::meshstudio::installMeshStudioBackstage(*wnd, vn::appfw::CommandPolicy{});
    ASSERT_NE(pages.open, nullptr);
    ASSERT_NE(pages.export_page, nullptr);
    ASSERT_NE(pages.open_item, nullptr);
    ASSERT_NE(pages.reload_item, nullptr);
    ASSERT_NE(pages.export_item, nullptr);

    // Roles, not ids, place file pages before the shell's plugin/help navigation.
    EXPECT_EQ(pages.open->role(), guifw::BackstagePageRole::Open);
    EXPECT_EQ(pages.export_page->role(), guifw::BackstagePageRole::Export);
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Open), pages.open.get());
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Export), pages.export_page.get());
    EXPECT_EQ(pages.open->provider(), vn::String(u8"meshstudio"));
    EXPECT_EQ(pages.export_page->provider(), vn::String(u8"meshstudio"));
    EXPECT_LT(pageIndex(*backstage, pages.open.get()), pageIndex(*backstage, pages.export_page.get()));

    // The Open page is the READ side of the file pair: opening a file, and re-reading the file this document was
    // opened from (meshstudio-reload.md 2.6).
    ASSERT_EQ(pages.open->numItems(), 2);
    EXPECT_EQ(pages.open->itemAt(0), pages.open_item.get());
    EXPECT_EQ(pages.open_item->command(), vn::String(u8"open_mesh"));
    EXPECT_EQ(pages.open->itemAt(1), pages.reload_item.get());
    EXPECT_EQ(pages.reload_item->command(), vn::String(u8"reload_document"));
    ASSERT_EQ(pages.export_page->numItems(), 1);
    EXPECT_EQ(pages.export_page->itemAt(0), pages.export_item.get());
    EXPECT_EQ(pages.export_item->command(), vn::String(u8"export"));

    vn::meshstudio::removeMeshStudioBackstage(*wnd, pages);
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Open), nullptr);
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Export), nullptr);
    EXPECT_EQ(pages.open, nullptr);
    EXPECT_EQ(pages.export_page, nullptr);
    EXPECT_EQ(pages.open_item, nullptr);
    EXPECT_EQ(pages.reload_item, nullptr);
    EXPECT_EQ(pages.export_item, nullptr);
}

TEST(MeshStudioBackstageTest, WithdrawsOnlyItsOwnPages)
{
    auto wnd = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    auto* shell_page = new guifw::BackstagePage();
    shell_page->setId(u8"vine.backstage.help");
    shell_page->setRole(guifw::BackstagePageRole::Help);
    shell_page->setProvider(u8"app_shell");
    backstage->addPage(shell_page);

    auto pages = vn::meshstudio::installMeshStudioBackstage(*wnd, vn::appfw::CommandPolicy{});
    ASSERT_NE(pages.open, nullptr);
    vn::meshstudio::removeMeshStudioBackstage(*wnd, pages);

    EXPECT_EQ(backstage->numPages(), 1);
    EXPECT_EQ(backstage->pageAt(0), shell_page) << "the shell's page must survive a plugin unload";
}

TEST(MeshStudioBackstageTest, ACommandTheProductHidesGetsNoPage)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"export") };

    auto pages = vn::meshstudio::installMeshStudioBackstage(*wnd, policy);
    EXPECT_NE(pages.open, nullptr);
    EXPECT_EQ(pages.export_page, nullptr) << "a page exists to hold its entry";
    EXPECT_EQ(pages.export_item, nullptr);
    EXPECT_NE(backstage->findPage(guifw::BackstagePageRole::Open), nullptr);
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Export), nullptr);
}

TEST(MeshStudioBackstageTest, AHiddenEntryLeavesThePageHoldingTheOther)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"reload_document") };

    auto pages = vn::meshstudio::installMeshStudioBackstage(*wnd, policy);
    ASSERT_NE(pages.open, nullptr) << "the page still holds the open entry";
    ASSERT_NE(pages.open_item, nullptr);
    EXPECT_EQ(pages.reload_item, nullptr);
    EXPECT_EQ(pages.open->numItems(), 1);
    vn::meshstudio::removeMeshStudioBackstage(*wnd, pages);

    // Neither entry shown: no page is created for an Open page with nothing on it.
    policy.hidden = { vn::String(u8"open_mesh"), vn::String(u8"reload_document") };
    auto none     = vn::meshstudio::installMeshStudioBackstage(*wnd, policy);
    EXPECT_EQ(none.open, nullptr);
    EXPECT_EQ(none.open_item, nullptr);
    EXPECT_EQ(none.reload_item, nullptr);
}
