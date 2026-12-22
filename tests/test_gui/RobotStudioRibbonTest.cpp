// The product's ribbon and Backstage contributions: the Edit tab sits beside the shell's Render page and names the
// commands the plugin registers, and every entry it builds carries the product's own icon. A command icon is the
// same kind of thing as the button's label - it says what the command DOES - so a row of blank buttons is a
// regression this file pins. The palette every icon is drawn in is `scripts/check_icons.py`'s rule, not this
// file's.
//
// The installers are ordinary functions, not plugin metadata, so the cases call the same code the plugin's load()
// calls.

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include <QCoreApplication>
#include <QEvent>
#include <QIcon>
#include <QString>
#include <QToolButton>
#include <QWidget>

#include <vine/String.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/DockPanelToggles.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>
#include <vine/appfw/gui/RibbonBar.hpp>
#include <vine/appfw/gui/RibbonGroup.hpp>
#include <vine/appfw/gui/RibbonTab.hpp>
#include <robotstudio/kit/DeviceKinds.hpp>

#include "DeviceDocument.hpp"
#include "LinkListPanel.hpp"
#include "MaterialListPanel.hpp"
#include "PanelIcons.hpp"
#include "RoboticsDocumentTypes.hpp"
#include "SceneRenderView.hpp"
#include "TeachingPanel.hpp"
#include "WorkcellDocument.hpp"
#include "commands/AddCoordinateCommand.hpp"
#include "commands/AddDeviceCommand.hpp"
#include "commands/AddLinkCommand.hpp"
#include "commands/AddRigidObjectCommand.hpp"
#include "commands/ReloadRoboticsDocumentCommand.hpp"
#include "RobotStudioBackstage.hpp"
#include "RobotStudioRibbon.hpp"
#include "FilePages.hpp"

namespace guifw = vn::appfw::gui;

namespace
{

/// The command buttons a group built, in the order the widget tree holds them.
QList<QToolButton*> buttonsOf(guifw::RibbonGroup& group)
{
    return group.impl<QWidget>()->findChildren<QToolButton*>();
}

/// One command button of a group, by the label it states.
QToolButton* buttonNamed(guifw::RibbonGroup& group, const vn::String& text)
{
    for (QToolButton* button : buttonsOf(group)) {
        if (button->text().toStdString() == text.as_std_str()) {
            return button;
        }
    }
    return nullptr;
}

/// A document type registered and shown, as the plugin's load() sets it up.
bool showDocumentType(vn::appfw::DocumentManager& documents, guifw::DocumentViewRegistry& views)
{
    robotstudio::installRobotStudioDocumentTypes(documents);
    return views.registerView(vn::String(robotstudio::DeviceDocument::kTypeId),
                              &robotstudio::createSceneRenderView) &&
           views.registerView(vn::String(robotstudio::WorkcellDocument::kTypeId),
                              &robotstudio::createSceneRenderView);
}

/// The tab the product adds, built the way the plugin builds it at load time.
guifw::RibbonTab* installRobotTab(guifw::MainWindow& window, const robotstudio::PanelGroups& panels = {})
{
    auto* bar = window.ribbonBar();
    auto* render_tab = new guifw::RibbonTab();
    render_tab->setId(u8"vine.tab.render");
    render_tab->setRole(guifw::RibbonTabRole::View);
    // The shell's page is the RENDER page: the title is what tells the two apart (2.39).
    render_tab->setTitle(u8"Render");
    bar->addTab(render_tab);

    // No panels by default: this file is about the commands, and a panel toggle names a dock rather than a command.
    static_cast<void>(robotstudio::installRobotStudioRibbon(window, vn::appfw::CommandPolicy{}, panels));
    return bar->findTab(u8"robotstudio.tab.edit");
}

} // namespace

TEST(RobotStudioRibbonTest, EveryButtonOnTheEditTabCarriesAnIcon)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* tab = installRobotTab(*wnd);
    ASSERT_NE(tab, nullptr);
    EXPECT_EQ(tab->role(), guifw::RibbonTabRole::Tools);
    EXPECT_EQ(tab->title(), vn::String(u8"Edit")) << "the title names the subject: the open document, not the product";
    ASSERT_EQ(tab->numGroups(), 3)
      << "Document, Link and Object; the Panels group needs a dock to name, and creation is not a ribbon action";

    int buttons = 0;
    for (int group = 0; group < tab->numGroups(); ++group) {
        for (QToolButton* button : buttonsOf(*tab->groupAt(group))) {
            ++buttons;
            EXPECT_FALSE(button->icon().isNull())
              << "the button '" << button->text().toStdString() << "' states no icon (3.20)";
        }
    }
    EXPECT_EQ(buttons, 5) << "Reload, Add link and the scene's three creations";
}

TEST(RobotStudioRibbonTest, TheObjectGroupIsWhereTheSceneIsAssembled)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* tab = installRobotTab(*wnd);
    ASSERT_NE(tab, nullptr);

    // A device and a rigid object are the bodies a workcell is assembled from, and a coordinate is a pose the scene
    // states on purpose; all three sit in one group rather than one being reachable only from the tree's menu (`2.38`).
    auto* object_group = tab->findGroup(u8"robotstudio.object");
    ASSERT_NE(object_group, nullptr);
    EXPECT_NE(nullptr, buttonNamed(*object_group, vn::appfw::translate("robotstudio", "Import device")));
    EXPECT_NE(nullptr, buttonNamed(*object_group, vn::appfw::translate("robotstudio", "Import rigid object")));
    EXPECT_NE(nullptr, buttonNamed(*object_group, vn::appfw::translate("robotstudio", "Add coordinate")));
}

TEST(RobotStudioRibbonTest, CreatesAndSavesNothingOnTheRibbon)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* tab = installRobotTab(*wnd);
    ASSERT_NE(tab, nullptr);

    // Creating a document and writing one to a file are file-like decisions, so they live in the Backstage where
    // opening one does (3.20). The tab is the editing surface of a document that is already open.
    EXPECT_EQ(tab->findGroup(u8"robotstudio.new"), nullptr) << "New is a Backstage page";
    for (int group = 0; group < tab->numGroups(); ++group) {
        for (QToolButton* button : buttonsOf(*tab->groupAt(group))) {
            const std::string text = button->text().toStdString();
            EXPECT_NE(text, vn::appfw::translate("robotstudio", "Save").as_std_str());
            EXPECT_NE(text, vn::appfw::translate("robotstudio", "Save as…").as_std_str());
            EXPECT_NE(text, vn::appfw::translate("robotstudio", "New").as_std_str());
        }
    }
}

TEST(RobotStudioRibbonTest, TheLinkGroupCreatesAndDoesNotRemove)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    auto* tab = installRobotTab(*wnd);
    ASSERT_NE(tab, nullptr);

    // Creating a link has no row to click, so it earns an entry beside the two imports; removing one names an existing
    // link, so its home is that link's own surfaces - the link list's menu and the link information panel (2.40).
    auto* link_group = tab->findGroup(u8"robotstudio.link");
    ASSERT_NE(link_group, nullptr);
    EXPECT_NE(nullptr, buttonNamed(*link_group, vn::appfw::translate("robotstudio", "Add link")));
    EXPECT_EQ(nullptr, buttonNamed(*link_group, vn::appfw::translate("robotstudio", "Remove link")));
}

TEST(RobotStudioRibbonTest, ATypeBoundGroupIsHiddenUnlessItsOwnDocumentIsOpen)
{
    // Hiding is derived from the commands' own declarations, so the commands are registered here: an unregistered one
    // is refused for NotRegistered, which is not a document-type refusal. The documents have to be the application's
    // manager - a local one fires no event the binding hears (2.32).
    auto* documents = vn::appfw::Application::current()->documentManager();
    ASSERT_NE(nullptr, documents);
    for (vn::appfw::Document* open : documents->documents()) {
        ASSERT_TRUE(documents->close(open).isClosed());
    }

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    for (const char8_t* name : { u8"add_link", u8"add_device", u8"add_rigid_object", u8"add_coordinate", u8"reload_document" }) {
        static_cast<void>(commands->unregisterCommand(vn::String(name)));
    }
    ASSERT_TRUE(commands->registerCommand<robotstudio::AddLinkCommand>(vn::String(u8"add_link")));
    ASSERT_TRUE(commands->registerCommand<robotstudio::AddDeviceCommand>(vn::String(u8"add_device")));
    ASSERT_TRUE(commands->registerCommand<robotstudio::AddRigidObjectCommand>(vn::String(u8"add_rigid_object")));
    ASSERT_TRUE(commands->registerCommand<robotstudio::AddCoordinateCommand>(vn::String(u8"add_coordinate")));
    ASSERT_TRUE(
      commands->registerCommand<robotstudio::ReloadRoboticsDocumentCommand>(vn::String(u8"reload_document")));

    auto  wnd   = std::make_unique<guifw::MainWindow>();
    auto* docks = wnd->dockPanelManager();
    ASSERT_NE(nullptr, docks);
    guifw::DocumentViewRegistry views;
    ASSERT_TRUE(showDocumentType(*documents, views));
    guifw::CentralDocumentHost host(*documents, views, *docks);

    auto* tab = installRobotTab(*wnd);
    ASSERT_NE(tab, nullptr);
    auto* document_group = tab->findGroup(u8"robotstudio.document");
    auto* link_group     = tab->findGroup(u8"robotstudio.link");
    auto* object_group   = tab->findGroup(u8"robotstudio.object");
    ASSERT_NE(nullptr, document_group);
    ASSERT_NE(nullptr, link_group);
    ASSERT_NE(nullptr, object_group);

    // NO DOCUMENT: the two type-bound groups are gone as well - "no document is open" is the same kind of fact as
    // "the wrong document is open", settled by the next New/Open - so the page states only what survives that: reload.
    EXPECT_TRUE(document_group->hasShownItems());
    EXPECT_FALSE(link_group->hasShownItems()) << "a group that needs a document is not shown before one is open (2.41)";
    EXPECT_FALSE(object_group->hasShownItems());

    // A DEVICE: the link verbs apply and the workcell's imports cannot, for as long as this document is open - the
    // Object group leaves the page with its title band instead of greying two buttons that can never wake up.
    auto* device = documents->create(vn::String(robotstudio::DeviceDocument::kTypeId));
    ASSERT_NE(nullptr, device);
    ASSERT_TRUE(documents->setCurrent(device));
    EXPECT_TRUE(document_group->hasShownItems()) << "reload serves both document types";
    EXPECT_TRUE(link_group->hasShownItems());
    EXPECT_FALSE(object_group->hasShownItems()) << "a group the open document cannot use is not shown (2.41)";

    // A SCENE: the other way round, by the same rule and with no document-type table on the surface.
    auto* scene = documents->create(vn::String(robotstudio::WorkcellDocument::kTypeId));
    ASSERT_NE(nullptr, scene);
    ASSERT_TRUE(documents->setCurrent(scene));
    EXPECT_FALSE(link_group->hasShownItems());
    EXPECT_TRUE(object_group->hasShownItems());

    // Back to the device: the links return on their own, because the state is derived and not stored.
    ASSERT_TRUE(documents->setCurrent(device));
    EXPECT_TRUE(link_group->hasShownItems());
    EXPECT_FALSE(object_group->hasShownItems());
}

TEST(RobotStudioRibbonTest, ARefusalTheDocumentCanOutliveKeepsItsButtonAndExplainsItself)
{
    auto* documents = vn::appfw::Application::current()->documentManager();
    ASSERT_NE(nullptr, documents);
    for (vn::appfw::Document* open : documents->documents()) {
        ASSERT_TRUE(documents->close(open).isClosed());
    }

    auto* commands = vn::appfw::Application::current()->commandManager();
    ASSERT_NE(nullptr, commands);
    static_cast<void>(commands->unregisterCommand(vn::String(u8"reload_document")));
    ASSERT_TRUE(
      commands->registerCommand<robotstudio::ReloadRoboticsDocumentCommand>(vn::String(u8"reload_document")));

    auto  wnd   = std::make_unique<guifw::MainWindow>();
    auto* docks = wnd->dockPanelManager();
    ASSERT_NE(nullptr, docks);
    guifw::DocumentViewRegistry views;
    ASSERT_TRUE(showDocumentType(*documents, views));
    guifw::CentralDocumentHost host(*documents, views, *docks);

    auto* tab = installRobotTab(*wnd);
    ASSERT_NE(tab, nullptr);
    auto* document_group = tab->findGroup(u8"robotstudio.document");
    ASSERT_NE(nullptr, document_group);
    QToolButton* reload = buttonNamed(*document_group, vn::appfw::translate("robotstudio", "Reload"));
    ASSERT_NE(nullptr, reload);

    // "No document open" is a refusal the next Open removes, so the entry stays and is disabled rather than taking the
    // whole page away: the reload button is the one thing the tab keeps saying before a document exists (2.41, R9).
    EXPECT_TRUE(document_group->hasShownItems()) << "the default policy greys a document-scope refusal";
    EXPECT_FALSE(reload->isEnabled());

    // The reason is the framework's, appended under the command's description. The sentence is translated, so the pin
    // is that a second line exists rather than what it says.
    const std::string tooltip = reload->toolTip().toStdString();
    EXPECT_NE(std::string::npos, tooltip.find('\n'))
      << "the refusal is appended under the description: " << tooltip;
}

TEST(RobotStudioRibbonTest, EveryPanelToggleCarriesItsPanelsPicture)
{
    auto  wnd   = std::make_unique<guifw::MainWindow>();
    auto* docks = wnd->dockPanelManager();
    ASSERT_NE(nullptr, docks);

    // One panel per subject, docked the way the plugin docks them and given the picture the plugin sets, so the View
    // page is built by the same call the product makes.
    auto* structure = docks->createPanel(u8"robotstudio.dock.test.structure",
                                         vn::appfw::translate("robotstudio", "Structure"),
                                         new robotstudio::LinkListPanel(), guifw::DockAreas::Right);
    ASSERT_NE(nullptr, structure);
    structure->setIcon(guifw::Icon(robotstudio::kStructurePanelIcon));

    auto* materials = docks->createPanel(u8"robotstudio.dock.test.materials",
                                         vn::appfw::translate("robotstudio", "Materials"),
                                         new robotstudio::MaterialListPanel(), guifw::DockAreas::Right);
    ASSERT_NE(nullptr, materials);
    materials->setIcon(guifw::Icon(robotstudio::kMaterialListPanelIcon));

    auto* teaching = docks->createPanel(u8"robotstudio.dock.test.teaching",
                                        vn::appfw::translate("robotstudio", "Teaching"),
                                        new robotstudio::TeachingPanel(), guifw::DockAreas::Right);
    ASSERT_NE(nullptr, teaching);
    teaching->setIcon(guifw::Icon(robotstudio::kTeachingPanelIcon));

    robotstudio::PanelGroups panels;
    panels.document.push_back(structure);
    panels.device.push_back(materials);
    panels.scene.push_back(teaching);

    auto* tab = installRobotTab(*wnd, panels);
    ASSERT_NE(tab, nullptr);
    auto* view_page = wnd->ribbonBar()->findTab(u8"robotstudio.tab.view");
    ASSERT_NE(view_page, nullptr) << "the window's own page is the product's (2.39)";
    EXPECT_EQ(view_page->role(), guifw::RibbonTabRole::View);
    EXPECT_EQ(view_page->title(), vn::appfw::translate("robotstudio", "View"));

    // One group per SUBJECT (2.26, 2.32): the document's panels, one device's, the scene's - not one band of six.
    auto* document_group = view_page->findGroup(u8"robotstudio.panels.document");
    auto* device_group   = view_page->findGroup(u8"robotstudio.panels.device");
    auto* scene_group    = view_page->findGroup(u8"robotstudio.panels.scene");
    ASSERT_NE(document_group, nullptr) << "the panels are the way back from hidden (2.26)";
    ASSERT_NE(device_group, nullptr);
    ASSERT_NE(scene_group, nullptr);
    EXPECT_EQ(view_page->numGroups(), 3);
    EXPECT_EQ(document_group->title(), vn::appfw::translate("robotstudio", "Document"));
    EXPECT_EQ(device_group->title(), vn::appfw::translate("robotstudio", "Device"));
    EXPECT_EQ(scene_group->title(), vn::appfw::translate("robotstudio", "Scene"));

    for (const char8_t* id : { u8"robotstudio.panels.document", u8"robotstudio.panels.device",
                               u8"robotstudio.panels.scene" }) {
        EXPECT_EQ(tab->findGroup(id), nullptr) << "the editing tab carries no view concern (2.32)";
        EXPECT_EQ(wnd->ribbonBar()->findTab(u8"vine.tab.render")->findGroup(id), nullptr)
          << "the shell's page of that name renders; it carries no product dock (2.39)";
    }

    for (guifw::RibbonGroup* group : { document_group, device_group, scene_group }) {
        const QList<QToolButton*> buttons = buttonsOf(*group);
        ASSERT_EQ(buttons.size(), 1) << "one panel was given to this group";
        EXPECT_FALSE(buttons.front()->icon().isNull())
          << "the toggle of '" << buttons.front()->text().toStdString() << "' has no icon";
    }
}

TEST(RobotStudioRibbonTest, APanelGroupWithNoPanelIsNotAdded)
{
    auto  wnd   = std::make_unique<guifw::MainWindow>();
    auto* docks = wnd->dockPanelManager();
    ASSERT_NE(nullptr, docks);

    // Only the device list: a page that stated Document or Scene would carry a band with no button in it.
    auto* materials = docks->createPanel(u8"robotstudio.dock.test.materials",
                                         vn::appfw::translate("robotstudio", "Materials"),
                                         new robotstudio::MaterialListPanel(), guifw::DockAreas::Right);
    ASSERT_NE(nullptr, materials);

    robotstudio::PanelGroups panels;
    panels.device.push_back(materials);

    auto* tab = installRobotTab(*wnd, panels);
    ASSERT_NE(tab, nullptr);
    auto* view_page = wnd->ribbonBar()->findTab(u8"robotstudio.tab.view");
    ASSERT_NE(view_page, nullptr);
    EXPECT_EQ(view_page->numGroups(), 1);
    EXPECT_NE(view_page->findGroup(u8"robotstudio.panels.device"), nullptr);
    EXPECT_EQ(view_page->findGroup(u8"robotstudio.panels.document"), nullptr);
    EXPECT_EQ(view_page->findGroup(u8"robotstudio.panels.scene"), nullptr);
}

TEST(RobotStudioRibbonTest, TheProductStatesItsOwnViewPageAfterTheEditingTab)
{
    auto  wnd   = std::make_unique<guifw::MainWindow>();
    auto* docks = wnd->dockPanelManager();
    ASSERT_NE(nullptr, docks);

    robotstudio::PanelGroups panels;
    auto*                  structure = docks->createPanel(u8"robotstudio.dock.test.structure",
                                                          vn::appfw::translate("robotstudio", "Structure"),
                                                          new robotstudio::LinkListPanel(), guifw::DockAreas::Right);
    ASSERT_NE(nullptr, structure);
    panels.document.push_back(structure);

    const auto toggles = robotstudio::installRobotStudioRibbon(*wnd, vn::appfw::CommandPolicy{}, panels);
    ASSERT_EQ(toggles.size(), 1) << "one toggle owner per group that was built";

    // The page is the product's own, whatever the host built: the shell's `vine.tab.render` is the render page, and a
    // window never states one name twice (2.39).
    auto* view_page = wnd->ribbonBar()->findTab(u8"robotstudio.tab.view");
    ASSERT_NE(view_page, nullptr);
    EXPECT_EQ(view_page->role(), guifw::RibbonTabRole::View);
    EXPECT_EQ(view_page->title(), vn::appfw::translate("robotstudio", "View"));
    ASSERT_NE(view_page->findGroup(u8"robotstudio.panels.document"), nullptr);
}

TEST(RobotStudioRibbonTest, EveryPanelPictureResolves)
{
    // A path that no longer names a file in res/robotstudio.qrc is a toggle with a blank picture, which no case above
    // would see: it sets the icon the plugin names and the plugin's own path is what this case checks.
    for (const char8_t* path : { robotstudio::kStructurePanelIcon, robotstudio::kPropertiesPanelIcon,
                                 robotstudio::kTeachingPanelIcon, robotstudio::kPosePanelIcon,
                                 robotstudio::kLinkListPanelIcon, robotstudio::kLinkInfoPanelIcon,
                                 robotstudio::kMaterialListPanelIcon, robotstudio::kDeviceInfoPanelIcon }) {
        const QIcon icon(QString::fromUtf8(reinterpret_cast<const char*>(path)));
        EXPECT_FALSE(icon.isNull()) << "the panel picture " << reinterpret_cast<const char*>(path)
                                    << " is not in res/robotstudio.qrc";
    }
}

TEST(RobotStudioBackstageTest, EveryEntryOnTheNewPageCarriesAnIcon)
{
    auto  wnd       = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    const auto pages = robotstudio::installRobotStudioBackstage(*wnd, vn::appfw::CommandPolicy{});
    ASSERT_NE(pages.new_page, nullptr);
    EXPECT_EQ(pages.new_page->role(), guifw::BackstagePageRole::New);
    EXPECT_EQ(backstage->findPage(guifw::BackstagePageRole::New), pages.new_page.get());
    EXPECT_EQ(pages.new_page->provider(), vn::String(u8"robotstudio"));

    // One entry per buildable kind, then the empty scene - the same catalogue-driven shape the command declares.
    const auto& kinds = robotstudio::kit::deviceKinds();
    ASSERT_EQ(pages.new_items.size(), kinds.size() + 1) << "one entry per catalogue row, plus the scene";

    for (const auto& item : pages.new_items) {
        ASSERT_NE(item, nullptr);
        EXPECT_FALSE(item->icon().isNull()) << "the entry '" << item->text().as_std_str() << "' states no icon (3.20)";
    }
    for (std::size_t index = 0; index < kinds.size(); ++index) {
        EXPECT_EQ(pages.new_items[index]->command(), vn::String(u8"create_device"));
        EXPECT_FALSE(pages.new_items[index]->text().empty()) << "a catalogue row the surface has no words for";
    }
    EXPECT_EQ(pages.new_items.back()->command(), vn::String(u8"create_scene"));
}

TEST(RobotStudioBackstageTest, TheShellOpenPageListsTheTypesWithTheirOwnIcons)
{
    auto  wnd       = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    vn::appfw::DocumentManager documents;
    robotstudio::installRobotStudioDocumentTypes(documents);
    vn::app_shell::FilePages file_pages;
    file_pages.install(*wnd, vn::appfw::CommandPolicy{}, documents);

    guifw::BackstagePage* open = backstage->findPage(u8"vine.backstage.open");
    ASSERT_NE(open, nullptr);
    EXPECT_EQ(open->role(), guifw::BackstagePageRole::Open);
    EXPECT_EQ(open->provider(), vn::String(u8"app_shell.files"));
    EXPECT_FALSE(open->icon().isNull()) << "the page states an icon like the entries it holds";
    ASSERT_EQ(open->numItems(), 2);

    // The shell page binds the framework's open flow with each type's id; the labels and icons are the types' own.
    guifw::RibbonAction* device_item = open->itemAt(0);
    guifw::RibbonAction* scene_item  = open->itemAt(1);
    ASSERT_NE(device_item, nullptr);
    ASSERT_NE(scene_item, nullptr);
    EXPECT_EQ(device_item->text(), vn::appfw::translate(u8"robotstudio", u8"Device"));
    EXPECT_EQ(device_item->command(), vn::String(u8"open_document_source"));
    ASSERT_TRUE(device_item->arguments().value<vn::String>(u8"type").has_value());
    EXPECT_EQ(*device_item->arguments().value<vn::String>(u8"type"), vn::String(u8"device"));
    EXPECT_EQ(scene_item->text(), vn::appfw::translate(u8"robotstudio", u8"Scene"));
    EXPECT_EQ(scene_item->command(), vn::String(u8"open_document_source"));
    ASSERT_TRUE(scene_item->arguments().value<vn::String>(u8"type").has_value());
    EXPECT_EQ(*scene_item->arguments().value<vn::String>(u8"type"), vn::String(u8"scene"));
    EXPECT_FALSE(device_item->icon().isNull());
    EXPECT_FALSE(scene_item->icon().isNull());
    // A device and a workcell are two different things to open, so the entries are not one picture twice.
    EXPECT_NE(device_item->icon().value().pixmap(24).toImage(),
              scene_item->icon().value().pixmap(24).toImage());
}

TEST(RobotStudioBackstageTest, TheShellSavePageStatesTheWriteHalfAfterOpen)
{
    auto  wnd       = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    vn::appfw::DocumentManager documents;
    robotstudio::installRobotStudioDocumentTypes(documents);

    // The product's New page and the shell's file pages share one Backstage: role order places New -> Open -> Save.
    const auto product_pages = robotstudio::installRobotStudioBackstage(*wnd, vn::appfw::CommandPolicy{});
    ASSERT_NE(product_pages.new_page, nullptr);
    vn::app_shell::FilePages file_pages;
    file_pages.install(*wnd, vn::appfw::CommandPolicy{}, documents);

    guifw::BackstagePage* open = backstage->findPage(u8"vine.backstage.open");
    guifw::BackstagePage* save = backstage->findPage(u8"vine.backstage.save");
    ASSERT_NE(open, nullptr);
    ASSERT_NE(save, nullptr);
    EXPECT_EQ(save->role(), guifw::BackstagePageRole::Save);
    EXPECT_EQ(save->provider(), vn::String(u8"app_shell.files"));
    ASSERT_EQ(save->numItems(), 2);
    guifw::RibbonAction* save_item    = save->itemAt(0);
    guifw::RibbonAction* save_as_item = save->itemAt(1);
    EXPECT_EQ(save_item->command(), vn::String(u8"save_document"));
    EXPECT_EQ(save_as_item->command(), vn::String(u8"save_document_as"));
    EXPECT_FALSE(save->icon().isNull());
    ASSERT_FALSE(save_item->icon().isNull());
    ASSERT_FALSE(save_as_item->icon().isNull());
    EXPECT_NE(save_item->icon().value().pixmap(24).toImage(),
              save_as_item->icon().value().pixmap(24).toImage())
      << "writing back and writing elsewhere are two entries, not one picture twice";

    auto index_of = [backstage](const guifw::BackstagePage* page) {
        for (int index = 0; index < backstage->numPages(); ++index) {
            if (backstage->pageAt(index) == page) {
                return index;
            }
        }
        return -1;
    };
    const int new_index  = index_of(product_pages.new_page.get());
    const int open_index = index_of(open);
    const int save_index = index_of(save);
    ASSERT_GE(new_index, 0);
    ASSERT_GE(open_index, 0);
    ASSERT_GE(save_index, 0);
    EXPECT_LT(new_index, open_index);
    EXPECT_LT(open_index, save_index) << "the write half follows the pages a document is chosen on";
}

TEST(RobotStudioBackstageTest, AHiddenWriteCommandLeavesNoSavePage)
{
    auto  wnd       = std::make_unique<guifw::MainWindow>();
    auto* backstage = new guifw::Backstage(wnd.get());
    wnd->setBackstage(backstage);

    vn::appfw::DocumentManager documents;
    robotstudio::installRobotStudioDocumentTypes(documents);

    vn::appfw::CommandPolicy policy;
    policy.hidden = { vn::String(u8"save_document"), vn::String(u8"save_document_as") };

    vn::app_shell::FilePages file_pages;
    file_pages.install(*wnd, policy, documents);
    EXPECT_EQ(backstage->findPage(u8"vine.backstage.save"), nullptr);
    EXPECT_NE(backstage->findPage(u8"vine.backstage.open"), nullptr)
      << "the save commands are what is hidden; opening still has rows";
}

// A CONTROL CONFIGURED BEFORE ITS PANEL NEVER GETS SHOWN AS A WINDOW: the wrappers are built detached - a command button
// reads its command's `shown` state, and a group shows its panel when its first entry arrives, both before a panel or a
// tab owns the widget. Showing a parentless widget maps it as a black top-level window for one turn, so the request
// waits for the widget's attachment (`Control::setVisible`, `appfw-dock-panels.md` 2.9).
TEST(RobotStudioRibbonTest, AControlConfiguredBeforeItsPanelIsNeverShownAsAWindow)
{
    auto  wnd = std::make_unique<guifw::MainWindow>();
    wnd->show();
    QCoreApplication::processEvents();

    struct WindowWatch : QObject {
        QStringList shown;

        bool eventFilter(QObject* watched, QEvent* event) override
        {
            auto* w = qobject_cast<QWidget*>(watched);
            // A control shown without a window (`Qt::WA_DontShowOnScreen`) is not a flash: nothing was mapped.
            if (w != nullptr && event->type() == QEvent::Show && w->isWindow() && w->parentWidget() == nullptr &&
                !w->testAttribute(Qt::WA_DontShowOnScreen)) {
                shown << QStringLiteral("%1 \"%2\"").arg(QString::fromLatin1(w->metaObject()->className()), w->windowTitle());
            }
            return QObject::eventFilter(watched, event);
        }
    } watch;

    qApp->installEventFilter(&watch);

    auto* group  = new guifw::RibbonGroup();
    group->setTitle(u8"Detached");
    auto* button = new guifw::RibbonButton();
    button->setText(u8"Entry");
    button->setVisible(true); // a detached control asking to be shown must not open a window
    group->addButton(button);

    auto* tab = new guifw::RibbonTab();
    tab->setTitle(u8"Detached");
    tab->addGroup(group);
    wnd->ribbonBar()->addTab(tab);
    QCoreApplication::processEvents();

    qApp->removeEventFilter(&watch);
    EXPECT_TRUE(watch.shown.isEmpty()) << "configuring a detached control showed " << watch.shown.size()
                                       << " window(s): " << watch.shown.join(QStringLiteral(", ")).toStdString();
    EXPECT_TRUE(button->isVisible()) << "the request still applies once the panel owns the button";
}
