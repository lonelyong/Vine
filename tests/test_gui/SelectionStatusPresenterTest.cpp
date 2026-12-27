// The shared shell status presenter: it follows the current view's SelectionDomains ability, mirrors the active id
// through a mirror-safe picker, hides without an ability and withdraws by provider on unload.

#include <gtest/gtest.h>

#include <cstddef>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include <QComboBox>
#include <QString>
#include <QWidget>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/gui/CentralDocumentHost.hpp>
#include <vine/appfw/gui/DocumentView.hpp>
#include <vine/appfw/gui/DocumentViewRegistry.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/MainWindow.hpp>
#include <vine/appfw/gui/RibbonComboBox.hpp>
#include <vine/appfw/gui/SelectionDomains.hpp>
#include <vine/appfw/gui/StatusBar.hpp>
#include <vine/appfw/gui/StatusBarItem.hpp>

#include "SelectionStatusPresenter.hpp"

namespace
{

using namespace vn::appfw;
using namespace vn::appfw::gui;
namespace app_shell = vn::app_shell;

constexpr const char8_t* kAbilityType = u8"presenter_ability";
constexpr const char8_t* kPlainType   = u8"presenter_plain";
constexpr const char8_t* kEmptyType   = u8"presenter_empty";

struct PresenterPayload final : public vn::Object {
    VN_OBJECT_META_DECL;

    vn::String type_id;
    vn::String title;
};

VN_OBJECT_META_IMPL(PresenterPayload, vn::Object)

class PresenterDocument final : public Document {
  public:
    PresenterDocument(vn::String type_id, vn::String title)
      : type_id_(std::move(type_id))
      , title_(std::move(title))
    {}

    vn::String typeId() const override
    {
        return type_id_;
    }

    vn::String title() const override
    {
        return title_;
    }

    bool isDirty() const override
    {
        return false;
    }

  private:
    vn::String type_id_;
    vn::String title_;
};

bool registerType(DocumentManager& documents, const char8_t* type_id)
{
    DocumentTypeRegistration registration;
    registration.type_id = type_id;
    if (!documents.registerType(registration)) {
        return false;
    }
    return documents.registerOpener<PresenterPayload>({
      .type_id = type_id,
      .open    = [type_id](const PresenterPayload& payload) -> std::unique_ptr<Document> {
          return std::make_unique<PresenterDocument>(type_id, payload.title);
      },
      .refine  = [type_id](const PresenterPayload& payload) { return payload.type_id == vn::String(type_id) ? 1 : 0; },
    });
}

Document* openDocument(DocumentManager& documents, const char8_t* type_id, const char8_t* title)
{
    PresenterPayload payload;
    payload.type_id = type_id;
    payload.title   = title;
    return documents.open(&payload);
}

class PlainView final : public DocumentView {
  public:
    explicit PlainView(Document& document)
      : DocumentView(document, new QWidget())
    {}

    UIElement* content() override
    {
        return this;
    }

    void activate() override {}
};

class AbilityView final : public DocumentView, public SelectionDomains {
  public:
    AbilityView(Document& document, bool offer_options)
      : DocumentView(document, new QWidget())
    {
        if (offer_options) {
            options_ = {
                SelectionDomainOption{ vn::String(u8"one"), vn::String(u8"One") },
                SelectionDomainOption{ vn::String(u8"two"), vn::String(u8"Two") },
                SelectionDomainOption{ vn::String(u8"three"), vn::String(u8"Three") },
            };
            active_ = u8"one";
        }
    }

    UIElement* content() override
    {
        return this;
    }

    void activate() override {}

    std::span<const SelectionDomainOption> selectionDomains() const override
    {
        return options_;
    }

    vn::String activeSelectionDomain() const override
    {
        return active_;
    }

    bool setActiveSelectionDomain(const vn::String& id) override
    {
        if (id.empty() || id == refuse_id_) {
            return false;
        }
        bool offered = false;
        for (const SelectionDomainOption& option : options_) {
            if (option.id == id) {
                offered = true;
                break;
            }
        }
        if (!offered) {
            return false;
        }
        if (active_ == id) {
            return true;
        }
        active_ = id;
        vn::EventArgs args;
        activeSelectionDomainChanged.trigger(*this, args);
        return true;
    }

    void refuseNextSet(const vn::String& id)
    {
        refuse_id_ = id;
    }

  private:
    std::vector<SelectionDomainOption> options_;
    vn::String                         active_;
    vn::String                         refuse_id_;
};

struct PresenterScene {
    DocumentManager           documents;
    DocumentViewRegistry      views;
    MainWindow                window;
    DockPanelManager*         docks = nullptr;
    CentralDocumentHost       host;

    PresenterScene()
      : docks(window.dockPanelManager())
      , host(documents, views, *docks)
    {
        EXPECT_TRUE(registerType(documents, kAbilityType));
        EXPECT_TRUE(registerType(documents, kPlainType));
        EXPECT_TRUE(registerType(documents, kEmptyType));
        EXPECT_TRUE(views.registerView(kAbilityType, [](Document& document) -> std::unique_ptr<DocumentView> {
            return std::make_unique<AbilityView>(document, true);
        }));
        EXPECT_TRUE(views.registerView(kPlainType, [](Document& document) -> std::unique_ptr<DocumentView> {
            return std::make_unique<PlainView>(document);
        }));
        EXPECT_TRUE(views.registerView(kEmptyType, [](Document& document) -> std::unique_ptr<DocumentView> {
            return std::make_unique<AbilityView>(document, false);
        }));
    }
};

StatusBarItem* selectionItem(StatusBar& bar)
{
    return bar.findItem(u8"app_shell.statusbar.selection");
}

RibbonComboBox* pickerOf(StatusBarItem* item)
{
    return item != nullptr ? dynamic_cast<RibbonComboBox*>(item->content()) : nullptr;
}

} // namespace

TEST(SelectionStatusPresenterTest, FollowsTheCurrentViewAndMirrorsBothDirections)
{
    PresenterScene scene;
    auto*          bar = scene.window.statusBar();
    ASSERT_NE(bar, nullptr);

    auto presenter = std::make_unique<app_shell::SelectionStatusPresenter>(scene.window, &scene.host);

    auto* item = selectionItem(*bar);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->role(), StatusBarItemRole::Document);
    EXPECT_EQ(item->side(), StatusBarSide::Right);
    EXPECT_EQ(item->provider(), vn::String(u8"app_shell"));
    EXPECT_FALSE(bar->isItemVisible(item)) << "no current view yet: registered but hidden";

    auto* picker = pickerOf(item);
    ASSERT_NE(picker, nullptr);
    EXPECT_EQ(picker->itemCount(), 0);
    EXPECT_EQ(picker->tooltip(), vn::appfw::translate("app_shell", "What a click selects"));
    EXPECT_GT(picker->minimumWidth(), 0);

    int picker_events = 0;
    auto picker_connection = picker->selection_changed.connect([&picker_events](RibbonComboBox&, vn::EventArgs&) {
        ++picker_events;
    });

    // Opening a document does not select it, so nothing changes until setCurrent();
    Document* ability_doc = openDocument(scene.documents, kAbilityType, u8"ability");
    ASSERT_NE(ability_doc, nullptr);
    EXPECT_FALSE(bar->isItemVisible(item));

    ASSERT_TRUE(scene.documents.setCurrent(ability_doc));
    EXPECT_TRUE(bar->isItemVisible(item));
    EXPECT_EQ(picker->itemCount(), 3);
    EXPECT_EQ(picker->itemId(0), vn::String(u8"one"));
    EXPECT_EQ(picker->itemText(0), vn::String(u8"One"));
    EXPECT_EQ(picker->currentId(), vn::String(u8"one"));

    auto* view = dynamic_cast<AbilityView*>(scene.host.currentView());
    ASSERT_NE(view, nullptr);

    // External change reaches the picker silently (no user-pick event).
    EXPECT_TRUE(view->setActiveSelectionDomain(u8"two"));
    EXPECT_EQ(picker->currentId(), vn::String(u8"two"));
    EXPECT_EQ(picker_events, 0) << "a mirrored external change is not a user pick";

    // A user pick calls the view ability and the resulting event mirrors silently.
    auto* native = picker->impl<QComboBox>();
    ASSERT_NE(native, nullptr);
    native->setCurrentIndex(picker->findId(u8"three"));
    EXPECT_EQ(picker_events, 1);
    EXPECT_EQ(view->activeSelectionDomain(), vn::String(u8"three"));
    EXPECT_EQ(picker->currentId(), vn::String(u8"three"));

    // A refused pick is re-mirrored to the ability's real active id.
    view->refuseNextSet(u8"one");
    native->setCurrentIndex(picker->findId(u8"one"));
    EXPECT_EQ(picker_events, 2);
    EXPECT_EQ(view->activeSelectionDomain(), vn::String(u8"three"));
    EXPECT_EQ(picker->currentId(), vn::String(u8"three"))
      << "a refused setter must not leave the picker showing the refused choice";
    view->refuseNextSet(vn::String());

    // A view without the ability hides the registered item and clears the picker.
    Document* plain_doc = openDocument(scene.documents, kPlainType, u8"plain");
    ASSERT_NE(plain_doc, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(plain_doc));
    EXPECT_FALSE(bar->isItemVisible(item));
    EXPECT_EQ(item, selectionItem(*bar)) << "the item stays registered while hidden";
    EXPECT_EQ(picker->itemCount(), 0);
    EXPECT_EQ(picker->currentId(), vn::String());

    // Switching back preserves the per-view active domain and repopulates the picker.
    ASSERT_TRUE(scene.documents.setCurrent(ability_doc));
    EXPECT_TRUE(bar->isItemVisible(item));
    EXPECT_EQ(picker->itemCount(), 3);
    EXPECT_EQ(picker->currentId(), vn::String(u8"three"));

    // A view deriving the ability with an empty table is hidden too (the contract rejects it, the presenter guards it).
    Document* empty_doc = openDocument(scene.documents, kEmptyType, u8"empty");
    ASSERT_NE(empty_doc, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(empty_doc));
    EXPECT_FALSE(bar->isItemVisible(item));
    EXPECT_EQ(picker->itemCount(), 0);

    ASSERT_TRUE(scene.documents.setCurrent(ability_doc));
    EXPECT_TRUE(bar->isItemVisible(item));

    // Floating/docking keeps the same current view, so the item stays shown with the same state.
    scene.host.setFloating(*ability_doc, true);
    ASSERT_TRUE(scene.host.isFloating(*ability_doc));
    EXPECT_TRUE(bar->isItemVisible(item));
    EXPECT_EQ(picker->currentId(), vn::String(u8"three"));
    scene.host.setFloating(*ability_doc, false);
    EXPECT_TRUE(bar->isItemVisible(item));

    // Closing the current view announces null before destroying it; the presenter releases it and hides.
    ASSERT_TRUE(scene.documents.close(ability_doc).isClosed());
    EXPECT_FALSE(bar->isItemVisible(item));
    EXPECT_EQ(picker->itemCount(), 0);
    EXPECT_EQ(scene.documents.current(), plain_doc);

    // A fresh document reflects its own default domain (per-view state, not a remembered global preference).
    Document* second_ability = openDocument(scene.documents, kAbilityType, u8"second");
    ASSERT_NE(second_ability, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(second_ability));
    EXPECT_TRUE(bar->isItemVisible(item));
    EXPECT_EQ(picker->itemCount(), 3);
    EXPECT_EQ(picker->currentId(), vn::String(u8"one"));
    EXPECT_FALSE(second_ability->isDirty());

    // Unload path: the shell withdraws by provider before deleting the presenter wrappers.
    EXPECT_EQ(bar->removeItems(u8"app_shell"), 1);
    EXPECT_EQ(selectionItem(*bar), nullptr);
    picker_connection.disconnect();
    presenter.reset();
    EXPECT_EQ(bar->numItems(), 0);
}

TEST(SelectionStatusPresenterTest, BindsAnAlreadyCurrentViewThroughTheInitialRead)
{
    PresenterScene scene;

    // A document already current before the presenter exists: the event is not replayed, so the presenter reads
    // currentView() once after connecting.
    Document* document = openDocument(scene.documents, kAbilityType, u8"initial");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(document));
    auto* view = dynamic_cast<AbilityView*>(scene.host.currentView());
    ASSERT_NE(view, nullptr);
    ASSERT_TRUE(view->setActiveSelectionDomain(u8"two"));

    auto presenter = std::make_unique<app_shell::SelectionStatusPresenter>(scene.window, &scene.host);
    auto* bar      = scene.window.statusBar();
    ASSERT_NE(bar, nullptr);
    auto* item = selectionItem(*bar);
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(bar->isItemVisible(item));
    auto* picker = pickerOf(item);
    ASSERT_NE(picker, nullptr);
    EXPECT_EQ(picker->itemCount(), 3);
    EXPECT_EQ(picker->currentId(), vn::String(u8"two"));

    // Live updates still follow after the initial bind.
    EXPECT_TRUE(view->setActiveSelectionDomain(u8"three"));
    EXPECT_EQ(picker->currentId(), vn::String(u8"three"));
}

TEST(SelectionStatusPresenterTest, OutlivesItsWindowWithoutTouchingTheDeadStatusBar)
{
    std::unique_ptr<app_shell::SelectionStatusPresenter> presenter;
    {
        PresenterScene scene;
        Document* document = openDocument(scene.documents, kAbilityType, u8"vanishing-window");
        ASSERT_NE(document, nullptr);
        ASSERT_TRUE(scene.documents.setCurrent(document));

        presenter = std::make_unique<app_shell::SelectionStatusPresenter>(scene.window, &scene.host);
        ASSERT_NE(selectionItem(*scene.window.statusBar()), nullptr);
        scene.window.statusBar()->setItemVisible(selectionItem(*scene.window.statusBar()), true);
    }

    // The host, view and window are gone (a host may tear its window down before unloading the plugin). The
    // presenter's item container died with the status bar; destroying the wrapper and its subscriptions must be inert.
    presenter.reset();
}
