// The shared shell status presenter: it follows the current view's SelectionDomains + SelectionSummary abilities,
// shows a right-side mode button with a popup option list and a left-side selection-summary label as separate items,
// hides each without content and withdraws both by provider on unload.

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

StatusBarItem* modeItemOf(StatusBar& bar)
{
    return bar.findItem(u8"app_shell.statusbar.selection_mode");
}

StatusBarItem* summaryItemOf(StatusBar& bar)
{
    return bar.findItem(u8"app_shell.statusbar.selection_summary");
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

    auto* mode_item    = modeItemOf(*bar);
    auto* summary_item = summaryItemOf(*bar);
    ASSERT_NE(mode_item, nullptr);
    ASSERT_NE(summary_item, nullptr);
    EXPECT_EQ(bar->numItems(), 2) << "the mode action and summary readout are separate status items";
    EXPECT_EQ(mode_item->title(), vn::appfw::translate("app_shell", "Selection mode"));
    EXPECT_EQ(summary_item->title(), vn::appfw::translate("app_shell", "Selection info"));
    EXPECT_EQ(mode_item->role(), StatusBarItemRole::Document);
    EXPECT_EQ(summary_item->role(), StatusBarItemRole::Document);
    EXPECT_EQ(mode_item->side(), StatusBarSide::Right) << "the mode action belongs to the stable right zone";
    EXPECT_EQ(summary_item->side(), StatusBarSide::Left) << "the variable summary belongs to the left readout zone";
    EXPECT_EQ(mode_item->provider(), vn::String(u8"app_shell"));
    EXPECT_EQ(summary_item->provider(), vn::String(u8"app_shell"));
    EXPECT_EQ(mode_item->overflowPriority(), StatusBarItem::kOverflowPriorityAction);
    EXPECT_EQ(summary_item->overflowPriority(), StatusBarItem::kOverflowPriorityReadout);
    EXPECT_GT(mode_item->overflowPriority(), summary_item->overflowPriority());
    EXPECT_FALSE(bar->isItemVisible(mode_item)) << "no current view yet: registered but hidden";
    EXPECT_FALSE(bar->isItemVisible(summary_item)) << "no current view yet: registered but hidden";

    auto* mode_widget    = mode_item->content() != nullptr ? mode_item->content()->impl<QWidget>() : nullptr;
    auto* summary_widget = summary_item->content() != nullptr ? summary_item->content()->impl<QWidget>() : nullptr;
    ASSERT_NE(mode_widget, nullptr);
    ASSERT_NE(summary_widget, nullptr);
    EXPECT_EQ(mode_widget->findChild<QComboBox*>(), nullptr) << "the mode switcher is a popup button, not a combo box";
    auto* mode    = modeButtonOf(mode_item);
    auto* summary = summaryLabelOf(summary_item);
    auto* menu    = modeMenuOf(mode_item);
    ASSERT_NE(mode, nullptr);
    ASSERT_NE(summary, nullptr);
    ASSERT_NE(menu, nullptr);
    EXPECT_EQ(mode, mode_widget) << "the mode button is the mode item's content";
    EXPECT_EQ(summary, summary_widget) << "the summary label is the summary item's content";
    EXPECT_EQ(mode->parentWidget(), mode_item->impl<QWidget>()) << "the mode button sits in its item container";
    EXPECT_EQ(summary->parentWidget(), summary_item->impl<QWidget>()) << "the summary label sits in its item container";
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
    EXPECT_FALSE(bar->isItemVisible(mode_item));
    EXPECT_FALSE(bar->isItemVisible(summary_item));

    ASSERT_TRUE(scene.documents.setCurrent(ability_doc));
    EXPECT_TRUE(bar->isItemVisible(mode_item));
    EXPECT_FALSE(bar->isItemVisible(summary_item)) << "nothing selected yet: the summary readout stays hidden";
    EXPECT_TRUE(summary->isHidden());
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

    // Selection summary owns its own left-side item and shows/hides independently of the mode action.
    view->setSummary(u8"2 faces");
    EXPECT_TRUE(bar->isItemVisible(summary_item));
    EXPECT_FALSE(summary->isHidden());
    EXPECT_EQ(summary->text(), QStringLiteral("2 faces"));
    EXPECT_TRUE(bar->isItemVisible(mode_item));
    EXPECT_FALSE(mode->isHidden());
    view->setSummary(vn::String());
    EXPECT_FALSE(bar->isItemVisible(summary_item));
    EXPECT_TRUE(summary->isHidden());
    EXPECT_TRUE(summary->text().isEmpty());
    EXPECT_TRUE(bar->isItemVisible(mode_item)) << "the mode action stays visible without a summary";

    // A view without the ability hides both registered items and clears the menu/summary.
    Document* plain_doc = openDocument(scene.documents, kPlainType, u8"plain");
    ASSERT_NE(plain_doc, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(plain_doc));
    EXPECT_FALSE(bar->isItemVisible(mode_item));
    EXPECT_FALSE(bar->isItemVisible(summary_item));
    EXPECT_EQ(mode_item, modeItemOf(*bar)) << "the items stay registered while hidden";
    EXPECT_EQ(summary_item, summaryItemOf(*bar));
    EXPECT_EQ(menu->actions().size(), 0);
    EXPECT_TRUE(summary->isHidden());
    EXPECT_FALSE(mode->icon().isNull());

    // Switching back preserves the per-view active domain and repopulates the menu.
    ASSERT_TRUE(scene.documents.setCurrent(ability_doc));
    EXPECT_TRUE(bar->isItemVisible(mode_item));
    EXPECT_FALSE(bar->isItemVisible(summary_item));
    ASSERT_EQ(menu->actions().size(), 3);
    EXPECT_EQ(activeAction(menu)->text(), QStringLiteral("Three"));

    // A view deriving the ability with an empty table is hidden too (the contract rejects it, the presenter guards it).
    Document* empty_doc = openDocument(scene.documents, kEmptyType, u8"empty");
    ASSERT_NE(empty_doc, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(empty_doc));
    EXPECT_FALSE(bar->isItemVisible(mode_item));
    EXPECT_FALSE(bar->isItemVisible(summary_item));
    EXPECT_EQ(menu->actions().size(), 0);

    ASSERT_TRUE(scene.documents.setCurrent(ability_doc));
    EXPECT_TRUE(bar->isItemVisible(mode_item));

    // Floating/docking keeps the same current view, so the items stay shown with the same state.
    scene.host.setFloating(*ability_doc, true);
    ASSERT_TRUE(scene.host.isFloating(*ability_doc));
    EXPECT_TRUE(bar->isItemVisible(mode_item));
    EXPECT_EQ(activeAction(menu)->text(), QStringLiteral("Three"));
    scene.host.setFloating(*ability_doc, false);
    EXPECT_TRUE(bar->isItemVisible(mode_item));

    // Closing the current view announces null before destroying it; the presenter releases it and hides.
    ASSERT_TRUE(scene.documents.close(ability_doc).isClosed());
    EXPECT_FALSE(bar->isItemVisible(mode_item));
    EXPECT_FALSE(bar->isItemVisible(summary_item));
    EXPECT_EQ(menu->actions().size(), 0);
    EXPECT_EQ(scene.documents.current(), plain_doc);

    // A fresh document reflects its own default domain (per-view state, not a remembered global preference).
    Document* second_ability = openDocument(scene.documents, kAbilityType, u8"second");
    ASSERT_NE(second_ability, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(second_ability));
    EXPECT_TRUE(bar->isItemVisible(mode_item));
    ASSERT_EQ(menu->actions().size(), 3);
    EXPECT_EQ(activeAction(menu)->text(), QStringLiteral("One"));
    EXPECT_FALSE(second_ability->isDirty());

    // Unload path: the shell withdraws both items by provider before deleting the presenter wrappers.
    EXPECT_EQ(bar->removeItems(u8"app_shell"), 2);
    EXPECT_EQ(modeItemOf(*bar), nullptr);
    EXPECT_EQ(summaryItemOf(*bar), nullptr);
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
    auto* mode_item    = modeItemOf(*bar);
    auto* summary_item = summaryItemOf(*bar);
    ASSERT_NE(mode_item, nullptr);
    ASSERT_NE(summary_item, nullptr);
    EXPECT_TRUE(bar->isItemVisible(mode_item));
    EXPECT_TRUE(bar->isItemVisible(summary_item));
    auto* menu    = modeMenuOf(mode_item);
    auto* summary = summaryLabelOf(summary_item);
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
    auto* mode_item    = modeItemOf(*bar);
    auto* summary_item = summaryItemOf(*bar);
    ASSERT_NE(mode_item, nullptr);
    ASSERT_NE(summary_item, nullptr);
    EXPECT_TRUE(bar->isItemVisible(summary_item)) << "a summary-only view still contributes selection status";
    EXPECT_FALSE(bar->isItemVisible(mode_item)) << "no domain options: the mode item is absent";
    auto* mode    = modeButtonOf(mode_item);
    auto* summary = summaryLabelOf(summary_item);
    ASSERT_NE(mode, nullptr);
    ASSERT_NE(summary, nullptr);
    EXPECT_TRUE(mode->isHidden());
    EXPECT_EQ(modeMenuOf(mode_item)->actions().size(), 0);
    EXPECT_FALSE(summary->isHidden());
    EXPECT_EQ(summary->text(), QStringLiteral("left"));

    // An empty summary hides the summary item; the next change brings it back without re-registering.
    view->setSummary(vn::String());
    EXPECT_TRUE(summary->isHidden());
    EXPECT_FALSE(bar->isItemVisible(summary_item));
    EXPECT_FALSE(bar->isItemVisible(mode_item));
    view->setSummary(u8"right");
    EXPECT_FALSE(summary->isHidden());
    EXPECT_EQ(summary->text(), QStringLiteral("right"));
    EXPECT_TRUE(bar->isItemVisible(summary_item));
    EXPECT_FALSE(bar->isItemVisible(mode_item));
    EXPECT_TRUE(mode->isHidden());

    EXPECT_EQ(bar->removeItems(u8"app_shell"), 2);
    EXPECT_EQ(modeItemOf(*bar), nullptr);
    EXPECT_EQ(summaryItemOf(*bar), nullptr);
    presenter.reset();
}

TEST(SelectionStatusPresenterTest, ModeButtonStaysAnchoredWhileSummaryTextChanges)
{
    PresenterScene scene;
    scene.window.show();
    const auto settle = [] {
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
    };
    settle();
    auto* bar = scene.window.statusBar();
    ASSERT_NE(bar, nullptr);

    Document* document = openDocument(scene.documents, kAbilityType, u8"layout");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(scene.documents.setCurrent(document));
    auto* view = dynamic_cast<AbilityView*>(scene.host.currentView());
    ASSERT_NE(view, nullptr);
    view->setSummary(u8"1面");

    auto presenter = std::make_unique<app_shell::SelectionStatusPresenter>(scene.window, &scene.host);
    auto* mode_item    = modeItemOf(*bar);
    auto* summary_item = summaryItemOf(*bar);
    ASSERT_NE(mode_item, nullptr);
    ASSERT_NE(summary_item, nullptr);
    EXPECT_EQ(bar->numItems(), 2);
    EXPECT_EQ(mode_item->side(), StatusBarSide::Right);
    EXPECT_EQ(summary_item->side(), StatusBarSide::Left);
    ASSERT_TRUE(bar->isItemVisible(mode_item));
    ASSERT_TRUE(bar->isItemVisible(summary_item));
    auto* mode    = modeButtonOf(mode_item);
    auto* summary = summaryLabelOf(summary_item);
    ASSERT_NE(mode, nullptr);
    ASSERT_NE(summary, nullptr);

    // A second right-side action appended after the mode button shares the anchored right group.
    Control other_content(new QLabel(QStringLiteral("other")));
    auto    other = std::make_unique<StatusBarItem>();
    other->setId(u8"test.right_action");
    other->setProvider(u8"test");
    other->setSide(StatusBarSide::Right);
    other->setOverflowPriority(StatusBarItem::kOverflowPriorityAction);
    ASSERT_TRUE(other->setContent(&other_content));
    ASSERT_EQ(bar->addItem(other.get(), StatusBarPlacement::append()).status, StatusBarPlaceStatus::Placed);
    settle();

    auto* native_bar = bar->impl<QWidget>();
    ASSERT_NE(native_bar, nullptr);
    const auto screen_x = [native_bar](const QWidget* widget) { return widget->mapTo(native_bar, QPoint(0, 0)).x(); };
    const int  initial_mode_x    = screen_x(mode);
    const int  initial_other_x   = screen_x(other->impl<QWidget>());
    const int  initial_summary_w = summary->width();
    EXPECT_GT(initial_mode_x, screen_x(summary)) << "the mode button sits in the right zone, the summary on the left";
    EXPECT_GT(initial_other_x, initial_mode_x) << "later right-side actions are appended to its right";

    // The summary is capped and elided; growing it must not move the mode button or another fixed right action.
    view->setSummary(u8"a very long selection summary whose width is capped and elided at the right edge of the bar");
    settle();
    EXPECT_GT(summary->width(), initial_summary_w) << "the summary really grew to its capped width";
    EXPECT_EQ(screen_x(mode), initial_mode_x) << "the mode button stays anchored on the right";
    EXPECT_EQ(screen_x(other->impl<QWidget>()), initial_other_x) << "other right-side actions stay put too";
    EXPECT_TRUE(bar->isItemVisible(mode_item));
    EXPECT_TRUE(bar->isItemVisible(summary_item));

    // A transient message replaces the left readout zone but never moves or hides the right-side actions.
    bar->showMessage(u8"a transient message that should not move the right-side buttons");
    settle();
    EXPECT_EQ(screen_x(mode), initial_mode_x) << "a transient message never moves the mode button";
    EXPECT_EQ(screen_x(other->impl<QWidget>()), initial_other_x) << "a transient message never moves right actions";
    EXPECT_TRUE(mode_item->impl<QWidget>()->isVisible());
    EXPECT_TRUE(other->impl<QWidget>()->isVisible());
    EXPECT_FALSE(summary_item->impl<QWidget>()->isVisible()) << "the left readout yields to the transient message";
    bar->showMessage(vn::String());
    settle();
    EXPECT_EQ(screen_x(mode), initial_mode_x);
    EXPECT_TRUE(summary_item->impl<QWidget>()->isVisible());

    // Hiding/removing another right action never changes the selection items' sides or registration.
    EXPECT_TRUE(bar->removeItem(other.get()));
    settle();
    EXPECT_EQ(bar->numItems(), 2);
    EXPECT_EQ(modeItemOf(*bar), mode_item);
    EXPECT_EQ(summaryItemOf(*bar), summary_item);
    EXPECT_TRUE(bar->isItemVisible(mode_item));
    EXPECT_TRUE(bar->isItemVisible(summary_item));

    EXPECT_EQ(bar->removeItems(u8"app_shell"), 2);
    EXPECT_EQ(modeItemOf(*bar), nullptr);
    EXPECT_EQ(summaryItemOf(*bar), nullptr);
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
        auto* bar = scene.window.statusBar();
        ASSERT_NE(modeItemOf(*bar), nullptr);
        ASSERT_NE(summaryItemOf(*bar), nullptr);
        bar->setItemVisible(modeItemOf(*bar), true);
        bar->setItemVisible(summaryItemOf(*bar), true);
    }

    // The host, view and window are gone (a host may tear its window down before unloading the plugin). The
    // presenters' item containers died with the status bar; destroying the wrappers and subscriptions must be inert.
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
        ASSERT_EQ(bar->removeItems(u8"app_shell"), 2);
        EXPECT_EQ(modeItemOf(*bar), nullptr);
        EXPECT_EQ(summaryItemOf(*bar), nullptr);

        // The item wrappers still own their unparented containers, while the window and status bar wrapper then die;
        // presenter teardown must not dereference the borrowed status bar.
    }

    presenter.reset();
}
