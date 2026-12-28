// Dock-panel extent is dock layout state, not content state: a page whose size hint grows (longer text, expanded tree,
// new selection) must not resize the pane or the tab group it lives in.

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QHeaderView>
#include <QLabel>
#include <QSizePolicy>
#include <QSplitter>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

#include <DockingPaneGeometry.h>

#include <vine/appfw/gui/Control.hpp>
#include <vine/appfw/gui/DockPanel.hpp>
#include <vine/appfw/gui/DockPanelManager.hpp>
#include <vine/appfw/gui/MainWindow.hpp>

namespace
{

using vn::appfw::gui::Control;
using vn::appfw::gui::DockAreas;
using vn::appfw::gui::DockPanel;
using vn::appfw::gui::MainWindow;

/// A page whose only content is one label; its text is the caller's way to change the page's size hint.
struct LabelPage {
    QWidget* root   = nullptr;
    QLabel*  label  = nullptr;
    Control* control = nullptr;

    explicit LabelPage(const QString& text)
      : root(new QWidget())
      , label(new QLabel(text))
      , control(nullptr)
    {
        auto* layout = new QVBoxLayout(root);
        layout->addWidget(label);
        control = new Control(root);
    }
};

void settle()
{
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
}

QWidget* findAncestorOfClass(QWidget* widget, const char* class_name)
{
    for (QWidget* current = widget; current != nullptr; current = current->parentWidget()) {
        if (QString::fromLatin1(current->metaObject()->className()) == QLatin1String(class_name)) {
            return current;
        }
    }
    return nullptr;
}

} // namespace

TEST(DockPanelSizingTest, ContentSizeChangesDoNotResizeTheDockedPane)
{
    MainWindow window;
    window.show();
    settle();

    auto* page = new LabelPage(QStringLiteral("short"));
    auto* panel = window.dockPanelManager()->createPanel(
      u8"test.dock.sizing.pane", u8"Information", page->control, DockAreas::Right);
    ASSERT_NE(panel, nullptr);
    settle();

    QWidget* pane = panel->impl<QWidget>();
    ASSERT_NE(pane, nullptr);

    // The pane starts from the dock layout's creation size, not from the content's preferred size.
    const int initial_width = pane->width();
    const int initial_hint  = pane->sizeHint().width();
    EXPECT_EQ(initial_hint, DockingPaneGeometry::defaultWidth);
    EXPECT_EQ(pane->sizeHint().height(), DockingPaneGeometry::defaultHeight);
    EXPECT_EQ(pane->minimumSizeHint().width(), DockingPaneGeometry::minimumWidth);
    EXPECT_EQ(pane->minimumSizeHint().height(), DockingPaneGeometry::minimumHeight);

    page->label->setText(
      QStringLiteral("a very very very very very very very very very very long title that should not resize the dock panel"));
    settle();

    EXPECT_EQ(pane->width(), initial_width) << "a content text change must not resize the dock pane";
    EXPECT_EQ(pane->sizeHint().width(), initial_hint)
      << "the page's size hint must not become the pane's size hint";

    // Replacing the content later follows the same rule.
    auto* replacement = new LabelPage(QStringLiteral("another extremely long replacement text that must stay inside the pane"));
    panel->setContent(replacement->control);
    settle();
    EXPECT_EQ(pane->width(), initial_width) << "setContent() must not resize the dock pane either";
    EXPECT_EQ(replacement->root->sizePolicy().horizontalPolicy(), QSizePolicy::Ignored);
    EXPECT_EQ(replacement->root->sizePolicy().verticalPolicy(), QSizePolicy::Ignored);
}

TEST(DockPanelSizingTest, AStructureTreeExpandingAndSelectingDoesNotResizeThePane)
{
    MainWindow window;
    window.show();
    settle();

    QWidget* root = new QWidget();
    auto* layout = new QVBoxLayout(root);
    layout->setContentsMargins(8, 8, 8, 8);
    auto* tree = new QTreeWidget(root);
    tree->setColumnCount(2);
    tree->setHeaderLabels({ QStringLiteral("Part"), QStringLiteral("Type") });
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    layout->addWidget(tree);

    auto* panel = window.dockPanelManager()->createPanel(
      u8"test.dock.sizing.structure", u8"Structure", new Control(root), DockAreas::Left);
    ASSERT_NE(panel, nullptr);
    settle();

    auto* root_row = new QTreeWidgetItem(tree, { QStringLiteral("assembly"), QStringLiteral("Assembly") });
    auto* part_row = new QTreeWidgetItem(root_row, { QStringLiteral("first"), QStringLiteral("Part") });
    auto* body_row = new QTreeWidgetItem(part_row, { QStringLiteral("box body"), QStringLiteral("Body") });
    settle();

    QWidget* pane = panel->impl<QWidget>();
    ASSERT_NE(pane, nullptr);
    const int initial_width = pane->width();
    const int initial_hint  = pane->sizeHint().width();

    root_row->setExpanded(true);
    part_row->setExpanded(true);
    body_row->setSelected(true);
    body_row->setText(0, QStringLiteral("a very long body name that would otherwise widen the structure panel"));
    tree->collapseAll();
    settle();

    EXPECT_EQ(pane->width(), initial_width) << "tree expansion, selection and text changes must not resize the pane";
    EXPECT_EQ(pane->sizeHint().width(), initial_hint);
}

TEST(DockPanelSizingTest, ContentChangesDoNotResizeATabGroup)
{
    MainWindow window;
    window.show();
    settle();

    auto* first = window.dockPanelManager()->createPanel(
      u8"test.dock.sizing.tab.first", u8"First", nullptr, DockAreas::Right);
    ASSERT_NE(first, nullptr);

    auto* page = new LabelPage(QStringLiteral("short"));
    auto* second = window.dockPanelManager()->createPanel(
      u8"test.dock.sizing.tab.second", u8"Second", page->control, DockAreas::Right);
    ASSERT_NE(second, nullptr);
    settle();
    ASSERT_EQ(second->state(), vn::appfw::gui::DockPanelState::Tabbed);

    QWidget* group = findAncestorOfClass(page->root, "DockingPaneTabbedContainer");
    ASSERT_NE(group, nullptr);
    const int initial_width = group->width();
    const int initial_hint  = group->sizeHint().width();
    EXPECT_EQ(initial_hint, DockingPaneGeometry::defaultWidth);

    // Even a page that takes its old preferred/minimum hints back cannot move the tab group.
    page->root->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    page->root->setMinimumSize(800, 600);
    page->label->setText(QStringLiteral("a very very very very very very very very very long value in a tab page"));
    settle();

    EXPECT_EQ(group->width(), initial_width) << "a tab page's content must not resize its tab group";
    EXPECT_EQ(group->sizeHint().width(), initial_hint);
}

TEST(DockPanelSizingTest, ContentChangesDoNotResizeABottomPanel)
{
    MainWindow window;
    window.show();
    settle();

    auto* page = new LabelPage(QStringLiteral("one line"));
    auto* panel = window.dockPanelManager()->createPanel(
      u8"test.dock.sizing.bottom", u8"Output", page->control, DockAreas::Bottom);
    ASSERT_NE(panel, nullptr);
    settle();

    QWidget* pane = panel->impl<QWidget>();
    ASSERT_NE(pane, nullptr);
    const int initial_height = pane->height();
    const int initial_hint   = pane->sizeHint().height();
    EXPECT_EQ(initial_hint, DockingPaneGeometry::defaultHeight);
    EXPECT_EQ(pane->minimumSizeHint().height(), DockingPaneGeometry::minimumHeight);

    page->root->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    page->root->setMinimumSize(800, 600);
    page->label->setText(QStringLiteral("one line\nsecond line\nthird line\nfourth line\nfifth line\nsixth line"));
    settle();

    EXPECT_EQ(pane->height(), initial_height) << "a vertical dock pane follows its splitter, not its content height";
    EXPECT_EQ(pane->sizeHint().height(), initial_hint);
}

TEST(DockPanelSizingTest, ResizingTheWindowLeavesDockedPaneExtentsAlone)
{
    MainWindow window;
    window.show();
    settle();

    // Dock in this order on purpose: Bottom, Right, Left puts the client branch two nested splitters below the root.
    // The root's stretch factor has to follow the branch that contains the client; when it does not, QSplitter gives
    // the extra window width to the left dock pane proportionally.
    auto* bottom_page = new LabelPage(QStringLiteral("bottom"));
    auto* bottom = window.dockPanelManager()->createPanel(
      u8"test.dock.resize.bottom", u8"Output", bottom_page->control, DockAreas::Bottom);
    ASSERT_NE(bottom, nullptr);

    auto* right_page = new LabelPage(QStringLiteral("right"));
    auto* right = window.dockPanelManager()->createPanel(
      u8"test.dock.resize.right", u8"Information", right_page->control, DockAreas::Right);
    ASSERT_NE(right, nullptr);

    auto* left_page = new LabelPage(QStringLiteral("left"));
    auto* left = window.dockPanelManager()->createPanel(
      u8"test.dock.resize.left", u8"Structure", left_page->control, DockAreas::Left);
    ASSERT_NE(left, nullptr);
    settle();

    QWidget* left_pane   = left->impl<QWidget>();
    QWidget* right_pane  = right->impl<QWidget>();
    QWidget* bottom_pane = bottom->impl<QWidget>();
    ASSERT_NE(left_pane, nullptr);
    ASSERT_NE(right_pane, nullptr);
    ASSERT_NE(bottom_pane, nullptr);

    const int left_width    = left_pane->width();
    const int right_width   = right_pane->width();
    const int bottom_height = bottom_pane->height();

    auto* window_widget = window.impl<QWidget>();
    ASSERT_NE(window_widget, nullptr);
    const int window_width  = window_widget->width();
    const int window_height = window_widget->height();
    window_widget->resize(window_width + 400, window_height + 300);
    settle();

    EXPECT_GT(window_widget->width(), window_width) << "the regression needs the window to actually grow";
    EXPECT_GT(window_widget->height(), window_height) << "the regression needs the window to actually grow";
    EXPECT_EQ(left_pane->width(), left_width) << "maximizing must grow the central area, not the left dock pane";
    EXPECT_EQ(right_pane->width(), right_width) << "maximizing must grow the central area, not the right dock pane";
    EXPECT_EQ(bottom_pane->height(), bottom_height) << "growing the window must not stretch the bottom dock pane";
}

TEST(DockPanelSizingTest, AContentPageCannotOverrideThePaneExtentContract)
{
    MainWindow window;
    window.show();
    settle();

    auto* page = new LabelPage(QStringLiteral("short"));
    auto* panel = window.dockPanelManager()->createPanel(
      u8"test.dock.sizing.hostile", u8"Structure", page->control, DockAreas::Right);
    ASSERT_NE(panel, nullptr);
    settle();

    QWidget* pane = panel->impl<QWidget>();
    ASSERT_NE(pane, nullptr);
    QSplitter* splitter = qobject_cast<QSplitter*>(pane->parentWidget());
    ASSERT_NE(splitter, nullptr);
    ASSERT_GE(splitter->indexOf(pane), 0);

    // Give the pane a user-chosen width first; content must never take it away.
    const int pane_index = splitter->indexOf(pane);
    QList<int> sizes = splitter->sizes();
    sizes[pane_index] = 320;
    for (int index = 0; index < sizes.size(); ++index) {
        if (index != pane_index) {
            sizes[index] = qMax(100, splitter->width() - 320);
        }
    }
    splitter->setSizes(sizes);
    settle();
    const int chosen_width = pane->width();

    // A page that restores Preferred/Expanding and sets a large minimum size still cannot resize the pane: the
    // container's own sizeHint/minimumSizeHint are the layout's contract, not the page's.
    page->root->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    page->root->setMinimumSize(800, 600);
    page->label->setText(QStringLiteral("a very long title that should be clipped inside the pane, not resize it"));
    settle();

    EXPECT_EQ(pane->width(), chosen_width);
    EXPECT_EQ(pane->sizeHint().width(), DockingPaneGeometry::defaultWidth);
    EXPECT_EQ(pane->sizeHint().height(), DockingPaneGeometry::defaultHeight);
    EXPECT_EQ(pane->minimumSizeHint().width(), DockingPaneGeometry::minimumWidth);
    EXPECT_EQ(pane->minimumSizeHint().height(), DockingPaneGeometry::minimumHeight);
}
