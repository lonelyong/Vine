// The product's Backstage contribution: Export is a role-ordered page whose entry is a command binding, and the
// plugin can withdraw exactly its own page on unload. The cases call the same installer the plugin calls. The Open
// page beside it is the shell's FilePages, built from the model type's registered open command (FilePagesTest).
// Reload is not here: it resets the current document's content, so its entry is a button on the Edit tab
// (meshstudio-reload.md 2.6, MeshStudioRibbonTest).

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
} // namespace

TEST(MeshStudioBackstageTest, AddsTheExportPageWithACommandBoundEntry)
{
    auto  wnd       = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    auto pages = meshstudio::installMeshStudioBackstage(*wnd, vn::appfw::CommandPolicy{});
    ASSERT_NE(pages.export_page, nullptr);
    ASSERT_NE(pages.export_item, nullptr);

    EXPECT_EQ(pages.export_page->role(), guifw::BackstagePageRole::Export);
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Export), pages.export_page.get());
    EXPECT_EQ(pages.export_page->provider(), vn::String(u8"meshstudio"));
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Open), nullptr)
      << "the Open page belongs to the shell, built from the model type's open command";

    // The Export page is the WRITE side of the file pair. Reload resets THIS document's content and lives on the Edit
    // tab instead (meshstudio-reload.md 2.6).
    ASSERT_EQ(pages.export_page->numItems(), 1);
    EXPECT_EQ(pages.export_page->itemAt(0), pages.export_item.get());
    EXPECT_EQ(pages.export_item->command(), vn::String(u8"export"));

    meshstudio::removeMeshStudioBackstage(*wnd, pages);
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Export), nullptr);
    EXPECT_EQ(pages.export_page, nullptr);
    EXPECT_EQ(pages.export_item, nullptr);
}

TEST(MeshStudioBackstageTest, WithdrawsOnlyItsOwnPage)
{
    auto  wnd       = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    auto* shell_page = new guifw::BackstagePage();
    shell_page->setId(u8"vine.backstage.help");
    shell_page->setRole(guifw::BackstagePageRole::Help);
    shell_page->setProvider(u8"app_shell");
    backstage->addPage(shell_page);

    auto pages = meshstudio::installMeshStudioBackstage(*wnd, vn::appfw::CommandPolicy{});
    ASSERT_NE(pages.export_page, nullptr);
    meshstudio::removeMeshStudioBackstage(*wnd, pages);

    EXPECT_EQ(backstage->numPages(), 1);
    EXPECT_EQ(backstage->pageAt(0), shell_page) << "the shell's page must survive a plugin unload";
}

TEST(MeshStudioBackstageTest, ACommandTheProductHidesGetsNoPage)
{
    auto  wnd       = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"export") };

    auto pages = meshstudio::installMeshStudioBackstage(*wnd, policy);
    EXPECT_EQ(pages.export_page, nullptr) << "a page exists to hold its entry";
    EXPECT_EQ(pages.export_item, nullptr);
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::Export), nullptr);
}
