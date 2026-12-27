// The shared shell status presenter: it follows the current view's SelectionDomains + SelectionSummary abilities,
// shows a mode button with a popup option list and a selection-summary label, hides without an ability and withdraws
// by provider on unload.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdlib>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include <QAction>
#include <QComboBox>
#include <QPoint>
#include <QCoreApplication>
#include <QLabel>
#include <QMenu>
#include <QString>
#include <QToolButton>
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
#include <vine/appfw/gui/SelectionDomains.hpp>
#include <vine/appfw/gui/SelectionSummary.hpp>
#include <vine/appfw/gui/StatusBar.hpp>
#include <vine/appfw/gui/StatusBarItem.hpp>

#include "SelectionStatusPresenter.hpp"

namespace
{

using namespace vn::appfw;
using namespace vn::appfw::gui;
namespace app_shell = vn::app_shell;

constexpr const char8_t* kAbilityType     = u8"presenter_ability";
constexpr const char8_t* kPlainType       = u8"presenter_plain";
constexpr const char8_t* kEmptyType       = u8"presenter_empty";
constexpr const char8_t* kSummaryOnlyType = u8"presenter_summary_only";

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

class SummaryOnlyView final : public DocumentView, public SelectionSummary {
  public:
    explicit SummaryOnlyView(Document& document)
      : DocumentView(document, new QWidget())
    {}

    UIElement* content() override
    {
        return this;
    }

    void activate() override {}

    vn::String selectionSummary() const override
    {
        return summary_;
    }

    void setSummary(const vn::String& summary)
    {
        if (summary_ == summary) {
            return;
        }
        summary_ = summary;
        vn::EventArgs args;
        selectionSummaryChanged.trigger(*this, args);
    }

  private:
    vn::String summary_;
};

class AbilityView final : public DocumentView, public SelectionDomains, public SelectionSummary {
  public:
    AbilityView(Document& document, bool offer_options)
      : DocumentView(document, new QWidget())
    {
        if (offer_options) {
            options_ = {
                SelectionDomainOption{ vn::String(u8"one"), vn::String(u8"One"), Icon(u8":/icons/show_tasks.svg") },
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

    vn::String selectionSummary() const override
    {
        return summary_;
    }

    void setSummary(const vn::String& summary)
    {
        if (summary_ == summary) {
            return;
        }
        summary_ = summary;
        vn::EventArgs args;
        selectionSummaryChanged.trigger(*this, args);
    }

  private:
    std::vector<SelectionDomainOption> options_;
    vn::String                         active_;
    vn::String                         refuse_id_;
    vn::String                         summary_;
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
        EXPECT_TRUE(registerType(documents, kSummaryOnlyType));
        EXPECT_TRUE(views.registerView(kAbilityType, [](Document& document) -> std::unique_ptr<DocumentView> {
            return std::make_unique<AbilityView>(document, true);
        }));
        EXPECT_TRUE(views.registerView(kPlainType, [](Document& document) -> std::unique_ptr<DocumentView> {
            return std::make_unique<PlainView>(document);
        }));
        EXPECT_TRUE(views.registerView(kEmptyType, [](Document& document) -> std::unique_ptr<DocumentView> {
            return std::make_unique<AbilityView>(document, false);
        }));
        EXPECT_TRUE(views.registerView(kSummaryOnlyType, [](Document& document) -> std::unique_ptr<DocumentView> {
            return std::make_unique<SummaryOnlyView>(document);
        }));
    }
};

StatusBarItem* selectionItem(StatusBar& bar)
{
    return bar.findItem(u8"app_shell.statusbar.selection");
}

QToolButton* modeButtonOf(StatusBarItem* item)
{
    auto* widget = item != nullptr && item->content() != nullptr ? item->content()->impl<QWidget>() : nullptr;
    if (widget == nullptr) {
        return nullptr;
    }
    if (auto* button = qobject_cast<QToolButton*>(widget); button != nullptr &&
                                                       button->objectName() == QStringLiteral("selectionModeButton")) {
        return button;
    }
    return widget->findChild<QToolButton*>(QStringLiteral("selectionModeButton"));
}

QLabel* summaryLabelOf(StatusBarItem* item)
{
    auto* widget = item != nullptr && item->content() != nullptr ? item->content()->impl<QWidget>() : nullptr;
    if (widget == nullptr) {
        return nullptr;
    }
    if (auto* label = qobject_cast<QLabel*>(widget); label != nullptr &&
                                                   label->objectName() == QStringLiteral("selectionSummary")) {
        return label;
    }
    return widget->findChild<QLabel*>(QStringLiteral("selectionSummary"));
}

QMenu* modeMenuOf(StatusBarItem* item)
{
    auto* button = modeButtonOf(item);
    return button != nullptr ? button->menu() : nullptr;
}

QAction* actionFor(QMenu* menu, const char8_t* id)
{
    if (menu == nullptr) {
        return nullptr;
    }
    const QString wanted = QString::fromUtf8(reinterpret_cast<const char*>(id));
    for (QAction* action : menu->actions()) {
        if (action->data().toString() == wanted) {
            return action;
        }
    }
    return nullptr;
}

QAction* activeAction(QMenu* menu)
{
    if (menu == nullptr) {
        return nullptr;
    }
    for (QAction* action : menu->actions()) {
        if (action->isChecked()) {
            return action;
        }
    }
    return nullptr;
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
    EXPECT_EQ(bar->numItems(), 1) << "the selection cluster is one status item";
    EXPECT_EQ(item->title(), vn::appfw::translate("app_shell", "Selection"));
    EXPECT_EQ(item->role(), StatusBarItemRole::Document);
    EXPECT_EQ(item->side(), StatusBarSide::Left);
    EXPECT_EQ(item->provider(), vn::String(u8"app_shell"));
    EXPECT_FALSE(bar->isItemVisible(item)) << "no current view yet: registered but hidden";

    auto* content = item->content() != nullptr ? item->content()->impl<QWidget>() : nullptr;
    ASSERT_NE(content, nullptr);
    EXPECT_EQ(content->findChild<QComboBox*>(), nullptr) << "the mode switcher is a popup button, not a combo box";
    auto* mode    = modeButtonOf(item);
    auto* summary = summaryLabelOf(item);
    auto* menu    = modeMenuOf(item);
    ASSERT_NE(mode, nullptr);
    ASSERT_NE(summary, nullptr);
    ASSERT_NE(menu, nullptr);
    EXPECT_EQ(mode->parentWidget(), content) << "the mode button and summary share one composite item content";
    EXPECT_EQ(summary->parentWidget(), content);
    EXPECT_TRUE(mode->styleSheet().contains(QStringLiteral("::menu-indicator")))
      << "the icon-only mode button hides the dropdown indicator so its glyph stays centered";
    EXPECT_TRUE(mode->styleSheet().contains(QStringLiteral("image: none")));
    EXPECT_TRUE(mode->styleSheet().contains(QStringLiteral("::menu-button { border: none; width: 0px; }")))
      << "the menu-button area reserves no width beside the centred glyph";
    EXPECT_FALSE(mode->icon().isNull()) << "fallback selection icon before any view";
    EXPECT_EQ(menu->actions().size(), 0);
    EXPECT_TRUE(summary->isHidden());
    EXPECT_TRUE(summary->text().isEmpty());
    const vn::String base_tooltip = vn::appfw::translate("app_shell", "What a click selects");
    const QString    base_text    = QString::fromUtf8(base_tooltip.as_std_str().c_str());
    EXPECT_EQ(mode->toolTip(), base_text);
    EXPECT_EQ(mode->accessibleName(), base_text);

    // Opening a document does not select it, so nothing changes until setCurrent();
    Document* ability_doc = openDocument(scene.documents, kAbilityType, u8"ability");
    ASSERT_NE(ability_doc, nullptr);
    EXPECT_FALSE(bar->isItemVisible(item));

    ASSERT_TRUE(scene.documents.setCurrent(ability_doc));
    EXPECT_TRUE(bar->isItemVisible(item));
    EXPECT_TRUE(summary->isHidden()) << "nothing selected yet: the summary readout stays hidden";
    EXPECT_FALSE(mode->isHidden());
    ASSERT_EQ(menu->actions().size(), 3);
    QAction* one   = actionFor(menu, u8"one");
    QAction* two   = actionFor(menu, u8"two");
    QAction* three = actionFor(menu, u8"three");
    ASSERT_NE(one, nullptr);
    ASSERT_NE(two, nullptr);
    ASSERT_NE(three, nullptr);
    EXPECT_EQ(one->text(), QStringLiteral("One"));
    EXPECT_EQ(two->text(), QStringLiteral("Two"));
    EXPECT_EQ(three->text(), QStringLiteral("Three"));
    EXPECT_FALSE(one->icon().isNull()) << "the option icon reaches the popup entry";
    EXPECT_TRUE(two->icon().isNull()) << "a null option icon stays text-only";
    EXPECT_TRUE(one->isCheckable());
    EXPECT_TRUE(one->isChecked());
    EXPECT_EQ(activeAction(menu), one);
    EXPECT_TRUE(mode->toolTip().contains(QStringLiteral("One")));
    EXPECT_TRUE(mode->accessibleName().contains(QStringLiteral("One")));

    auto* view = dynamic_cast<AbilityView*>(scene.host.currentView());
    ASSERT_NE(view, nullptr);

    // External change reaches the button/menu silently.
    EXPECT_TRUE(view->setActiveSelectionDomain(u8"two"));
    EXPECT_FALSE(one->isChecked());
    EXPECT_TRUE(two->isChecked());
    EXPECT_EQ(activeAction(menu), two);
    EXPECT_TRUE(mode->toolTip().contains(QStringLiteral("Two")));
    EXPECT_FALSE(mode->icon().isNull()) << "a text-only option keeps the fallback status icon";

    // A user pick through the popup action calls the view ability and updates the mirrored state.
    three->trigger();
    EXPECT_EQ(view->activeSelectionDomain(), vn::String(u8"three"));
    EXPECT_TRUE(three->isChecked());
    EXPECT_EQ(activeAction(menu), three);
    EXPECT_TRUE(mode->toolTip().contains(QStringLiteral("Three")));

    // A refused pick is re-mirrored to the ability's real active id.
    view->refuseNextSet(u8"one");
    one->trigger();
    EXPECT_EQ(view->activeSelectionDomain(), vn::String(u8"three"));
    EXPECT_FALSE(one->isChecked());
    EXPECT_TRUE(three->isChecked())
      << "a refused setter must not leave the button/menu showing the refused choice";
    view->refuseNextSet(vn::String());

    // Selection summary follows the view's SelectionSummary ability and hides on empty inside the same item.
    view->setSummary(u8"2 faces");
    EXPECT_TRUE(bar->isItemVisible(item));
    EXPECT_FALSE(summary->isHidden());
    EXPECT_EQ(summary->text(), QStringLiteral("2 faces"));
    EXPECT_FALSE(mode->isHidden());
    view->setSummary(vn::String());
    EXPECT_TRUE(bar->isItemVisible(item)) << "the mode switcher keeps the cluster visible";
    EXPECT_TRUE(summary->isHidden());
    EXPECT_TRUE(summary->text().isEmpty());

    // A view without the ability hides the one registered item and clears the menu/summary.
    Document* plain_doc = openDocument(scene.documents, kPlainType, u8"plain");
    ASSERT_NE(plain_doc, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(plain_doc));
    EXPECT_FALSE(bar->isItemVisible(item));
    EXPECT_EQ(item, selectionItem(*bar)) << "the item stays registered while hidden";
    EXPECT_EQ(menu->actions().size(), 0);
    EXPECT_TRUE(summary->isHidden());
    EXPECT_FALSE(mode->icon().isNull());

    // Switching back preserves the per-view active domain and repopulates the menu.
    ASSERT_TRUE(scene.documents.setCurrent(ability_doc));
    EXPECT_TRUE(bar->isItemVisible(item));
    EXPECT_TRUE(summary->isHidden());
    ASSERT_EQ(menu->actions().size(), 3);
    EXPECT_EQ(activeAction(menu)->text(), QStringLiteral("Three"));

    // A view deriving the ability with an empty table is hidden too (the contract rejects it, the presenter guards it).
    Document* empty_doc = openDocument(scene.documents, kEmptyType, u8"empty");
    ASSERT_NE(empty_doc, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(empty_doc));
    EXPECT_FALSE(bar->isItemVisible(item));
    EXPECT_EQ(menu->actions().size(), 0);

    ASSERT_TRUE(scene.documents.setCurrent(ability_doc));
    EXPECT_TRUE(bar->isItemVisible(item));

    // Floating/docking keeps the same current view, so the item stays shown with the same state.
    scene.host.setFloating(*ability_doc, true);
    ASSERT_TRUE(scene.host.isFloating(*ability_doc));
    EXPECT_TRUE(bar->isItemVisible(item));
    EXPECT_EQ(activeAction(menu)->text(), QStringLiteral("Three"));
    scene.host.setFloating(*ability_doc, false);
    EXPECT_TRUE(bar->isItemVisible(item));

    // Closing the current view announces null before destroying it; the presenter releases it and hides.
    ASSERT_TRUE(scene.documents.close(ability_doc).isClosed());
    EXPECT_FALSE(bar->isItemVisible(item));
    EXPECT_EQ(menu->actions().size(), 0);
    EXPECT_EQ(scene.documents.current(), plain_doc);

    // A fresh document reflects its own default domain (per-view state, not a remembered global preference).
    Document* second_ability = openDocument(scene.documents, kAbilityType, u8"second");
    ASSERT_NE(second_ability, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(second_ability));
    EXPECT_TRUE(bar->isItemVisible(item));
    ASSERT_EQ(menu->actions().size(), 3);
    EXPECT_EQ(activeAction(menu)->text(), QStringLiteral("One"));
    EXPECT_FALSE(second_ability->isDirty());

    // Unload path: the shell withdraws by provider before deleting the presenter wrappers.
    EXPECT_EQ(bar->removeItems(u8"app_shell"), 1);
    EXPECT_EQ(selectionItem(*bar), nullptr);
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
    view->setSummary(u8"left");

    auto presenter = std::make_unique<app_shell::SelectionStatusPresenter>(scene.window, &scene.host);
    auto* bar      = scene.window.statusBar();
    ASSERT_NE(bar, nullptr);
    auto* item = selectionItem(*bar);
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(bar->isItemVisible(item));
    auto* menu    = modeMenuOf(item);
    auto* summary = summaryLabelOf(item);
    ASSERT_NE(menu, nullptr);
    ASSERT_NE(summary, nullptr);
    ASSERT_EQ(menu->actions().size(), 3);
    EXPECT_EQ(activeAction(menu)->text(), QStringLiteral("Two"));
    EXPECT_FALSE(summary->isHidden());
    EXPECT_EQ(summary->text(), QStringLiteral("left"));

    // Live updates still follow after the initial bind.
    EXPECT_TRUE(view->setActiveSelectionDomain(u8"three"));
    EXPECT_EQ(activeAction(menu)->text(), QStringLiteral("Three"));
    view->setSummary(u8"right");
    EXPECT_EQ(summary->text(), QStringLiteral("right"));
}

TEST(SelectionStatusPresenterTest, SummaryOnlyViewShowsSelectionStatusWithoutAModeButton)
{
    PresenterScene scene;
    auto*          bar = scene.window.statusBar();
    ASSERT_NE(bar, nullptr);

    Document* document = openDocument(scene.documents, kSummaryOnlyType, u8"summary-only");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(document));
    auto* view = dynamic_cast<SummaryOnlyView*>(scene.host.currentView());
    ASSERT_NE(view, nullptr);
    view->setSummary(u8"left");

    auto presenter = std::make_unique<app_shell::SelectionStatusPresenter>(scene.window, &scene.host);
    auto* item = selectionItem(*bar);
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(bar->isItemVisible(item)) << "a summary-only view still contributes selection status";
    auto* mode    = modeButtonOf(item);
    auto* summary = summaryLabelOf(item);
    ASSERT_NE(mode, nullptr);
    ASSERT_NE(summary, nullptr);
    EXPECT_TRUE(mode->isHidden()) << "no domain options: the mode button is absent";
    EXPECT_EQ(modeMenuOf(item)->actions().size(), 0);
    EXPECT_FALSE(summary->isHidden());
    EXPECT_EQ(summary->text(), QStringLiteral("left"));

    // An empty summary hides the item; the next change brings it back without re-registering.
    view->setSummary(vn::String());
    EXPECT_TRUE(summary->isHidden());
    EXPECT_FALSE(bar->isItemVisible(item));
    view->setSummary(u8"right");
    EXPECT_FALSE(summary->isHidden());
    EXPECT_EQ(summary->text(), QStringLiteral("right"));
    EXPECT_TRUE(bar->isItemVisible(item));
    EXPECT_TRUE(mode->isHidden());

    EXPECT_EQ(bar->removeItems(u8"app_shell"), 1);
    EXPECT_EQ(selectionItem(*bar), nullptr);
    presenter.reset();
}

TEST(SelectionStatusPresenterTest, KeepsModeButtonAndSummaryTogetherWhenOtherItemsComeAndGo)
{
    PresenterScene scene;
    scene.window.show();
    QCoreApplication::processEvents();
    auto* bar = scene.window.statusBar();
    ASSERT_NE(bar, nullptr);

    Document* document = openDocument(scene.documents, kAbilityType, u8"cluster");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(document));
    auto* view = dynamic_cast<AbilityView*>(scene.host.currentView());
    ASSERT_NE(view, nullptr);
    view->setSummary(u8"1面");

    auto presenter = std::make_unique<app_shell::SelectionStatusPresenter>(scene.window, &scene.host);
    ASSERT_EQ(bar->numItems(), 1) << "the selection cluster is a single registered item";
    auto* item = selectionItem(*bar);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->side(), StatusBarSide::Left);
    EXPECT_TRUE(bar->isItemVisible(item));
    auto* content = item->content() != nullptr ? item->content()->impl<QWidget>() : nullptr;
    auto* mode    = modeButtonOf(item);
    auto* summary = summaryLabelOf(item);
    ASSERT_NE(content, nullptr);
    ASSERT_NE(mode, nullptr);
    ASSERT_NE(summary, nullptr);
    ASSERT_EQ(mode->parentWidget(), content);
    ASSERT_EQ(summary->parentWidget(), content);

    QCoreApplication::processEvents();
    const auto centers_aligned = [&] {
        const int mode_center =
          mode->mapTo(content, QPoint(0, 0)).y() + mode->height() / 2;
        const int summary_center =
          summary->mapTo(content, QPoint(0, 0)).y() + summary->height() / 2;
        return std::abs(mode_center - summary_center) <= 1;
    };
    const auto adjacent = [&] {
        const int summary_right = summary->mapTo(content, QPoint(0, 0)).x() + summary->width();
        const int mode_left     = mode->mapTo(content, QPoint(0, 0)).x();
        return mode_left >= summary_right && mode_left - summary_right <= 8;
    };
    ASSERT_TRUE(centers_aligned()) << "the mode button and summary readout share one vertical centre";
    ASSERT_TRUE(adjacent()) << "the summary readout sits immediately left of the mode button inside the same item";

    // Another status item added before/after and then removed or hidden never splits the cluster or moves its
    // controls into different items; the whole unit stays registered once and keeps its internal alignment.
    Control other_content(new QLabel(QStringLiteral("other")));
    auto other = std::make_unique<StatusBarItem>();
    other->setId(u8"test.other");
    other->setProvider(u8"test");
    other->setSide(StatusBarSide::Left);
    ASSERT_TRUE(other->setContent(&other_content));
    ASSERT_EQ(bar->addItem(other.get(), StatusBarPlacement::append()).status, StatusBarPlaceStatus::Placed);
    QCoreApplication::processEvents();
    EXPECT_EQ(bar->numItems(), 2);
    EXPECT_EQ(selectionItem(*bar), item);
    EXPECT_EQ(mode->parentWidget(), content);
    EXPECT_EQ(summary->parentWidget(), content);
    EXPECT_TRUE(bar->isItemVisible(item));
    EXPECT_TRUE(centers_aligned());
    EXPECT_TRUE(adjacent());

    bar->setItemVisible(other.get(), false);
    QCoreApplication::processEvents();
    EXPECT_TRUE(bar->isItemVisible(item));
    EXPECT_TRUE(centers_aligned());
    EXPECT_TRUE(adjacent());

    ASSERT_TRUE(bar->removeItem(other.get()));
    QCoreApplication::processEvents();
    EXPECT_EQ(bar->numItems(), 1);
    EXPECT_EQ(selectionItem(*bar), item);
    EXPECT_EQ(mode->parentWidget(), content);
    EXPECT_EQ(summary->parentWidget(), content);
    EXPECT_TRUE(centers_aligned());
    EXPECT_TRUE(adjacent());

    EXPECT_EQ(bar->removeItems(u8"app_shell"), 1);
    EXPECT_EQ(selectionItem(*bar), nullptr);
    presenter.reset();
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

TEST(SelectionStatusPresenterTest, DestroyingTheWindowAfterExternalRemovalIsSafe)
{
    std::unique_ptr<app_shell::SelectionStatusPresenter> presenter;
    {
        PresenterScene scene;
        Document*     document = openDocument(scene.documents, kAbilityType, u8"removed-then-closed");
        ASSERT_NE(document, nullptr);
        ASSERT_TRUE(scene.documents.setCurrent(document));

        presenter = std::make_unique<app_shell::SelectionStatusPresenter>(scene.window, &scene.host);
        auto* bar = scene.window.statusBar();
        ASSERT_NE(bar, nullptr);
        ASSERT_EQ(bar->removeItems(u8"app_shell"), 1);
        EXPECT_EQ(selectionItem(*bar), nullptr);

        // The item wrapper still owns its unparented container, while the window and status bar wrapper then die;
        // presenter teardown must not dereference the borrowed status bar.
    }

    presenter.reset();
}
