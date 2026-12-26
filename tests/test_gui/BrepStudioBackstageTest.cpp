#include <gtest/gtest.h>

#include <memory>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

#include "BrepStudioBackstage.hpp"

namespace guifw = vn::appfw::gui;

TEST(BrepStudioBackstageTest, AddsTheExportPageWithACommandBoundEntry)
{
    auto  wnd       = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    auto pages = brepstudio::installBrepStudioBackstage(*wnd, vn::appfw::CommandPolicy{});
    ASSERT_NE(pages.export_page, nullptr);
    ASSERT_NE(pages.export_item, nullptr);

    EXPECT_EQ(pages.export_page->role(), guifw::BackstagePageRole::Export);
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Export), pages.export_page.get());
    EXPECT_EQ(pages.export_page->provider(), vn::String(u8"brepstudio"));
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Open), nullptr)
      << "the Open page belongs to the shell, built from the brep type's readable formats";
    ASSERT_EQ(pages.export_page->numItems(), 1);
    EXPECT_EQ(pages.export_page->itemAt(0), pages.export_item.get());
    EXPECT_EQ(pages.export_item->command(), vn::String(u8"export_mesh"));

    brepstudio::removeBrepStudioBackstage(*wnd, pages);
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Export), nullptr);
    EXPECT_EQ(pages.export_page, nullptr);
    EXPECT_EQ(pages.export_item, nullptr);
}

TEST(BrepStudioBackstageTest, WithdrawsOnlyItsOwnPage)
{
    auto  wnd       = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    auto* shell_page = new guifw::BackstagePage();
    shell_page->setId(u8"vine.backstage.help");
    shell_page->setRole(guifw::BackstagePageRole::Help);
    shell_page->setProvider(u8"app_shell");
    backstage->addPage(shell_page);

    auto pages = brepstudio::installBrepStudioBackstage(*wnd, vn::appfw::CommandPolicy{});
    ASSERT_NE(pages.export_page, nullptr);
    brepstudio::removeBrepStudioBackstage(*wnd, pages);

    EXPECT_EQ(backstage->numPages(), 1);
    EXPECT_EQ(backstage->pageAt(0), shell_page) << "the shell's page must survive a plugin unload";
}

TEST(BrepStudioBackstageTest, ACommandTheProductHidesGetsNoPage)
{
    auto  wnd       = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"export_mesh") };

    auto pages = brepstudio::installBrepStudioBackstage(*wnd, policy);
    EXPECT_EQ(pages.export_page, nullptr) << "a page exists to hold its entry";
    EXPECT_EQ(pages.export_item, nullptr);
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Export), nullptr);
}
