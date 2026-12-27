/*
 * This file is part of DockingPanes. (https://github.com/KestrelRadarSensors/dockingpanes)
 *
 * (C) 2020 Kestrel Radar Sensors (https://www.kestrelradarsensors.com)
 *
 * DockingPanes is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * DockingPanes is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.

 * You should have received a copy of the GNU General Public License
 * along with DockingPanes.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <QApplication>
#include <QColor>
#include <QDebug>
#include <QDomDocument>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QSpacerItem>
#include <QStackedWidget>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <math.h>

#include "DockingPaneFlyoutWidget.h"
#include "DockingPaneGeometry.h"
#include "DockingPaneGlow.h"
#include "DockingPaneManager.h"
#include "DockingPaneTabbedContainer.h"
#include "DockingPaneTheme.h"
#include "DockingPaneTitleWidget.h"
#include "DockingToolButton.h"

DockingPaneTabbedContainer::DockingPaneTabbedContainer(QWidget* parent)
  : DockingPaneContainer(parent)
{

    m_draggedPane  = nullptr;
    m_floatingGlow = nullptr;

    auto* vLayout = new QVBoxLayout();

    m_isActive = false;

    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint);

    m_headerWidget = new QWidget();

    m_headerWidget->setAccessibleName("headerWidget");
    m_headerWidget->setObjectName("headerWidget");

    auto* hLayout = new QHBoxLayout();

    m_titleWidget = new DockingPaneTitleWidget("Widget");

    connect(m_titleWidget, &DockingPaneTitleWidget::titleBarStartMove, this, &DockingPaneTabbedContainer::onStartDragTitle);
    connect(m_titleWidget, &DockingPaneTitleWidget::titleBarEndMove, this, &DockingPaneTabbedContainer::onEndDragTitle);
    connect(m_titleWidget, &DockingPaneTitleWidget::titleBarMoved, this, &DockingPaneTabbedContainer::onMoveDragTitle);

    this->setFocusPolicy(Qt::StrongFocus);

    hLayout->addWidget(m_titleWidget);

    m_closeButton = new DockingToolButton(DockingToolButton::closeButtonInactive);
    m_pinButton   = new DockingToolButton(DockingToolButton::pinButtonInactive);

    connect(m_closeButton, &DockingToolButton::clicked, this, &DockingPaneTabbedContainer::onCloseButtonClicked);
    connect(m_pinButton, &DockingToolButton::clicked, this, &DockingPaneTabbedContainer::onPinButtonClicked);

    m_closeButton->setMaximumWidth(16);
    m_pinButton->setMaximumWidth(16);

    hLayout->addWidget(m_pinButton);
    hLayout->addWidget(m_closeButton);
    hLayout->addSpacerItem(new QSpacerItem(2, 0, QSizePolicy::Fixed));

    hLayout->setContentsMargins(0, 0, 0, 0);
    hLayout->setSpacing(0);

    m_headerWidget->setLayout(hLayout);
    m_headerWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

    vLayout->addWidget(m_headerWidget);

    m_clientLayout = new QGridLayout();

    m_clientLayout->setContentsMargins(0, 0, 0, 0);
    m_clientLayout->setVerticalSpacing(0);

    m_stackedWidget = new QStackedWidget();

    m_clientWidget = m_stackedWidget;
    DockingPaneGeometry::makePanePage(m_stackedWidget);

    m_clientLayout->addWidget(m_stackedWidget);

    vLayout->addLayout(m_clientLayout);

    vLayout->setSpacing(0);
    vLayout->setSizeConstraint(QLayout::SetNoConstraint);

    this->setLayout(vLayout);

    this->setFont(QFont("Segoe UI", 9));

    updateMargins();

    connect(qApp, &QApplication::focusChanged, this, &DockingPaneTabbedContainer::onFocusChanged);

    m_stackedWidget->setFocusPolicy(Qt::StrongFocus);

    m_id = QUuid::createUuid().toString();

    m_fromMousePressEvent = false;
}

DockingPaneTabbedContainer::~DockingPaneTabbedContainer()
{
    disconnect(qApp, &QApplication::focusChanged, this, &DockingPaneTabbedContainer::onFocusChanged);
}

bool DockingPaneTabbedContainer::addPane(DockingPaneContainer* child)
{
    if (auto* tabbedPane = qobject_cast<DockingPaneTabbedContainer*>(child)) {
        int                          i;
        QList<DockingPaneContainer*> paneList;

        tabbedPane->restoreChildWidgets();

        for (i = 0; i < tabbedPane->m_paneList.count(); i++) {
            paneList.append(tabbedPane->m_paneList.at(i));
        }

        for (i = 0; i < paneList.count(); i++) {
            addPane(paneList.at(i));
        }

        tabbedPane->m_paneList.clear();

        return (true);
    }

    m_paneList.append(child);

    m_stackedWidget->addWidget(child->clientWidget());

    m_stackedWidget->setCurrentWidget(child->clientWidget());

    setName(child->name());

    syncFeaturesFromCurrentPane();

    updateMargins();

    update();

    return (false);
}

int DockingPaneTabbedContainer::getPaneCount()
{
    return (m_paneList.count());
}

DockingPaneContainer* DockingPaneTabbedContainer::getPane(int index)
{
    return (m_paneList.at(index));
}

void DockingPaneTabbedContainer::saveLayout(QDomNode* parentNode, bool includeGeometry)
{
    QDomDocument doc = parentNode->ownerDocument();

    QDomElement domElement = doc.createElement(this->metaObject()->className());

    domElement.setAttribute("id", this->id());
    // Clamp: the stack can be empty/-1 while a pane is being closed, and m_paneList[index]
    // on an out-of-range index is undefined behaviour.
    const int selectedIndex = m_stackedWidget->currentIndex();

    domElement.setAttribute("selectedTab", (selectedIndex >= 0 && selectedIndex < m_paneList.count()) ? m_paneList.at(selectedIndex)->id() : QString());

    if (includeGeometry) {
        domElement.setAttribute("geometry", (QString)this->saveGeometry().toBase64());
    }

    QDomElement panesElement = doc.createElement("panes");

    domElement.appendChild(panesElement);

    foreach (DockingPaneContainer* pane, m_paneList) {
        QDomElement paneElement = doc.createElement("pane");

        paneElement.setAttribute("id", pane->id());

        panesElement.appendChild(paneElement);
    }

    parentNode->appendChild(domElement);
}

DockingPaneFlyoutWidget* DockingPaneTabbedContainer::openFlyout(bool hasFocus, QWidget* parent, FlyoutPosition pos, DockingPaneContainer* pane)
{
    const int paneIndex = m_paneList.indexOf(pane);

    // A pane that is not part of this group has no widget in the stack; building a flyout
    // around widget(-1) (null) asserted/crashed while adding it to the flyout layout.
    if (paneIndex < 0 || m_stackedWidget->widget(paneIndex) == nullptr) {
        qWarning() << "DockingPaneTabbedContainer::openFlyout: pane is not part of this tab group";

        return (nullptr);
    }

    m_flyoutWidget = new DockingPaneFlyoutWidget(hasFocus,
                                                 this,
                                                 pane,
                                                 static_cast<DockingPaneFlyoutWidget::FlyoutPosition>(pos),
                                                 m_stackedWidget->widget(paneIndex),
                                                 parent);

    connect(m_flyoutWidget, &DockingPaneFlyoutWidget::unpinContainer, this, &DockingPaneTabbedContainer::onUnpinContainer);
    connect(m_flyoutWidget, &DockingPaneFlyoutWidget::closeContainer, this, &DockingPaneTabbedContainer::onCloseContainer);
    connect(m_flyoutWidget, &DockingPaneFlyoutWidget::startDragFlyoutTitle, this, &DockingPaneTabbedContainer::onStartDragFlyoutTitle);
    connect(m_flyoutWidget, &DockingPaneFlyoutWidget::endDragFlyoutTitle, this, &DockingPaneTabbedContainer::onEndDragFlyoutTitle);
    connect(m_flyoutWidget, &DockingPaneFlyoutWidget::moveDragFlyoutTitle, this, &DockingPaneTabbedContainer::onMoveDragFlyoutTitle);

    m_flyoutWidget->show();

    // The flyout is a top-level tool window; raise it so it stays above the
    // whole main window (including any native render surface).
    m_flyoutWidget->raise();

    return (m_flyoutWidget);
}

bool DockingPaneTabbedContainer::replaceClientWidget(DockingPaneContainer* pane, QWidget* widget)
{
    const int index = m_paneList.indexOf(pane);

    if (index < 0) {
        return (false);
    }

    if (widget == nullptr) {
        return (true); // "keep": there is a page, and it is not being replaced
    }

    QWidget* page = m_stackedWidget->widget(index);

    if (page == widget) {
        return (true);
    }

    // The old page leaves the stack but is not deleted here: its owner (the host that swapped it out) decides. The new
    // page takes the same index, so the tab order is untouched.
    m_stackedWidget->removeWidget(page);

    // Record + bind the page before the stack adopts it: the stack's layout must ignore the page's size hints too.
    pane->setPageWidget(widget);
    m_stackedWidget->insertWidget(index, widget);

    m_stackedWidget->setCurrentIndex(index);

    return (true);
}

void DockingPaneTabbedContainer::setClientWidget(QWidget* widget)
{
    // Note: semantics differ from the base class — a tabbed container has no single
    // client; this only re-inserts the widget at its pane's index when it belongs to
    // a pane, and silently ignores it otherwise.
    int i = 0, insertIndex = -1;

    foreach (DockingPaneContainer* pane, m_paneList) {
        if (pane->clientWidget() == widget) {
            insertIndex = i;
            break;
        }

        i++;
    }

    if (insertIndex != -1) {
        m_stackedWidget->insertWidget(insertIndex, widget);
    }
}

void DockingPaneTabbedContainer::restoreChildWidgets()
{
    int             i;
    QList<QWidget*> widgets;

    for (i = 0; i < m_stackedWidget->count(); i++) {
        widgets.append(m_stackedWidget->widget(i));
    }

    for (i = 0; i < m_paneList.count(); i++) {
        m_paneList.at(i)->setClientWidget(widgets.at(i));
    }
}

void DockingPaneTabbedContainer::setVisiblePane(DockingPaneContainer* pane)
{
    if (m_paneList.contains(pane)) {
        m_stackedWidget->setCurrentIndex(m_paneList.indexOf(pane));

        setName(m_paneList.at(m_paneList.indexOf(pane))->name());

        syncFeaturesFromCurrentPane();

        update();

        m_stackedWidget->currentWidget()->setFocus();
    }
}

bool DockingPaneTabbedContainer::containsPane(DockingPaneContainer* pane)
{
    return (m_paneList.contains(pane));
}

void DockingPaneTabbedContainer::closePane(DockingPaneContainer* pane)
{
    int currentIndex = m_paneList.indexOf(pane);

    if (currentIndex < 0)
        return;

    // Check close callback on the pane being closed
    if (!pane->invokeCloseCallback())
        return;

    QWidget* widget = pane->clientWidget();

    pane->setClientWidget(widget);
    m_paneList.removeAt(currentIndex);
    m_stackedWidget->removeWidget(widget);

    this->dockingManager()->closePane(pane);

    if (m_paneList.isEmpty()) {
        hide();
        dockingManager()->deletePane(this);
        return;
    }

    updateMargins();
    update();

    int idx = qBound(0, m_stackedWidget->currentIndex(), m_paneList.count() - 1);

    m_stackedWidget->setCurrentIndex(idx);

    setName(m_paneList.at(idx)->name());

    syncFeaturesFromCurrentPane();

    if (m_paneList.count() <= 1) {
        restoreChildWidgets();

        if (state() == DockingPaneBase::Floating) {
            m_paneList.at(0)->move(this->pos());
            m_paneList.at(0)->resize(this->size());

            if (m_floatingGlow) {
                delete m_floatingGlow;
                m_floatingGlow = nullptr;
            }
        }
        else {
            dockingManager()->replacePane(this, m_paneList.at(0));
        }

        if (state() == DockingPaneBase::Floating) {
            m_paneList.at(0)->floatPane(m_paneList.at(0)->rect());
        }

        m_paneList.at(0)->show();

        if (m_paneList.at(0)->floatingGlow()) {
            m_paneList.at(0)->floatingGlow()->update();
        }

        m_paneList.clear();

        hide();

        dockingManager()->deletePane(this);
    }
}

void DockingPaneTabbedContainer::paintEvent(QPaintEvent*)
{

    QPainter p(this);

    // Header background: this override owns the whole paint (border + tab strip), so the fill that
    // DockingPaneContainer::paintEvent does for a single pane never runs here. Without it a tab group
    // keeps the inactive header colour while it holds the focus - the one cue that says which pane is active.
    p.fillRect(m_headerWidget->geometry(),
               m_isActive ? DockingPaneTheme::activeHeaderColor() : DockingPaneTheme::inactiveHeaderColor());

    QPen pen(DockingPaneTheme::borderColor());

    calculateButtonsRectangles();

    pen.setWidth(1);

    p.setPen(pen);

    QRect clientRect = this->rect();

    if (state() == Floating) {
        p.setPen(DockingPaneTheme::floatingBorderColor());
        p.drawLine(clientRect.topLeft(), clientRect.topRight());
        p.drawLine(clientRect.topLeft(), clientRect.bottomLeft());
        p.drawLine(clientRect.topRight(), clientRect.bottomRight());
        p.drawLine(clientRect.bottomLeft(), clientRect.bottomRight());

        clientRect.adjust(1, 1, -1, -1);
    }

    QRect rc = clientRect;

    if (m_paneList.count() > 1) {
        rc.adjust(0, 0, 0, -(5 + this->fontMetrics().height()));
    }

    p.drawLine(rc.topLeft(), rc.topRight());
    p.drawLine(rc.topLeft(), rc.bottomLeft());
    p.drawLine(rc.topRight(), rc.bottomRight());

    if (m_paneList.count() <= 1) {
        p.drawLine(rc.bottomLeft(), rc.bottomRight());

        return;
    }

    const QFont f = this->font();

    p.setFont(f);

    const QFontMetrics fm(f);

    int x = 0;

    QRect tr = rc;

    for (int i = 0; i < m_tabWidths.count(); i++) {
        p.setRenderHint(QPainter::Antialiasing, true);

        tr.setLeft(x);
        tr.setTop(rc.bottom());
        tr.setRight(x + m_tabWidths.at(i));
        tr.setBottom(clientRect.bottom());

        p.setPen(DockingPaneTheme::titleTextColor(false));
        p.setRenderHint(QPainter::Antialiasing, true);
        p.drawText(tr, Qt::AlignHCenter | Qt::AlignVCenter, fm.elidedText(m_paneList.at(i)->name(), Qt::ElideRight, tr.width()));

        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(pen);

        if (m_stackedWidget->currentIndex() == i) {
            p.drawLine(tr.topLeft(), tr.bottomLeft());
            p.drawLine(tr.bottomLeft(), tr.bottomRight());
            p.drawLine(tr.bottomRight(), tr.topRight());
        }
        else {
            p.drawLine(tr.topLeft(), tr.topRight());
        }

        x += m_tabWidths.at(i);
    }

    p.drawLine(tr.topRight(), rc.bottomRight());
}

void DockingPaneTabbedContainer::mousePressEvent(QMouseEvent* e)
{
    QRect buttonRect;
    int   x = 0;

    if (e->button() == Qt::LeftButton) {
        calculateButtonsRectangles();

        buttonRect.setTop(this->rect().bottom() - (5 + this->fontMetrics().height()));
        buttonRect.setBottom(this->rect().bottom());

        for (int i = 0; i < m_tabWidths.count(); i++) {
            buttonRect.setLeft(x);
            buttonRect.setRight(x + m_tabWidths.at(i));

            if (buttonRect.contains(e->pos())) {
                m_fromMousePressEvent = true;

                e->accept();

                m_stackedWidget->setCurrentIndex(i);

                grabMouse();

                setName(m_paneList.at(i)->name());

                // Keep the close button in sync with the newly selected tab's
                // closability (setVisiblePane() does this for the programmatic
                // path; tab clicks must do the same).
                syncFeaturesFromCurrentPane();

                update();

                m_clientWidget->setFocus();

                m_invalidTabRect = QRect();

                m_originalClickPos = mapToGlobal(e->pos());

                return;
            }

            x += m_tabWidths.at(i);
        }
    }
}

void DockingPaneTabbedContainer::mouseReleaseEvent(QMouseEvent* event)
{
    m_fromMousePressEvent = false;

    if (event->button() == Qt::LeftButton) {
        if (m_draggedPane) {
            dockingManager()->floatingPaneEndMove(m_draggedPane, this->mapToGlobal(event->pos()));
        }

        m_draggedPane = nullptr;

        releaseMouse();

        event->accept();

        if (m_paneList.isEmpty()) {
            hide();

            dockingManager()->deletePane(this);

            return;
        }

        if (m_paneList.count() <= 1) {
            restoreChildWidgets();

            if (state() == Floating) {
                m_paneList.at(0)->move(this->pos());
                m_paneList.at(0)->resize(this->size());

                if (m_floatingGlow) {
                    delete m_floatingGlow;
                    m_floatingGlow = nullptr;
                }
            }
            else {
                dockingManager()->replacePane(this, m_paneList.at(0));
            }

            if (state() == Floating) {
                m_paneList.at(0)->floatPane(m_paneList.at(0)->rect());
            }

            m_paneList.at(0)->show();

            if (m_paneList.at(0)->floatingGlow()) {
                m_paneList.at(0)->floatingGlow()->update();
            }

            m_paneList.clear();

            hide();

            dockingManager()->deletePane(this);
        }
    }
}

void DockingPaneTabbedContainer::mouseMoveEvent(QMouseEvent* e)
{

    if (!m_fromMousePressEvent) {
        return;
    }

    QRect tabRect = this->rect();

    tabRect.setTop(this->rect().bottom() - (5 + this->fontMetrics().height()));

    tabRect.adjust(-10, -10, 10, 10);

    if (!m_draggedPane) {
        if (!tabRect.contains(e->pos())) {

            const QPoint pos = mapToGlobal(this->rect().topLeft());

            const int currentIndex = m_stackedWidget->currentIndex();

            m_initialPos = this->mapToGlobal(e->pos());

            m_draggedPane = m_paneList.at(currentIndex);

            QWidget* widget = m_stackedWidget->currentWidget();

            m_draggedPane->setClientWidget(widget);
            m_paneList.removeAt(currentIndex);
            m_stackedWidget->removeWidget(widget);

            updateMargins();

            update();

            // The dragged tab may have been the only one: there is then no remaining tab
            // to take the name from, and the group disappears with this drag.
            if (!m_paneList.isEmpty()) {
                const int nextIndex = qBound(0, m_stackedWidget->currentIndex(), m_paneList.count() - 1);

                setName(m_paneList.at(nextIndex)->name());
            }

            m_draggedPane->resize(this->size());

            m_draggedPane->move(pos);
            m_draggedPane->floatPane(QPoint(0, 0));

            // Put the floating pane under the cursor: the point grabbed in the tab
            // strip maps to the middle of the pane's title bar. The title height is
            // font dependent, so it is measured instead of assumed.
            const QPoint grabGlobal = mapToGlobal(e->pos());
            m_draggedPane->move(grabGlobal - QPoint(0, qMax(1, m_draggedPane->titleHeight() / 2)));

            m_initialPos = grabGlobal;

            dockingManager()->floatingPaneStartMove(m_draggedPane, m_initialPos);

            // Hand the drag over to the pane's own title bar. Dragging the tab out
            // collapses the group it came from, and that container - the object that
            // grabbed the mouse for this drag - is deleted together with the group. The
            // title grabs the mouse for the rest of the drag, so the release, and with
            // it the drop onto a docking target, still arrives.
            m_draggedPane->continueDrag(grabGlobal);

            m_draggedPane         = nullptr;
            m_fromMousePressEvent = false;

            // Dragging the only tab out leaves the group empty: drop it, otherwise an
            // empty tabbed container stays in the layout (and in the pane list) forever.
            if (m_paneList.isEmpty()) {
                hide();

                dockingManager()->deletePane(this);
            }

            // The title now owns the grab; only give it up if the handover did not
            // happen, so the drag is never left without a grabber.
            if (QWidget::mouseGrabber() == this) {
                releaseMouse();
            }
        }
        else {
            QRect buttonRect;
            int   x = 0;

            calculateButtonsRectangles();

            buttonRect.setTop(this->rect().bottom() - (5 + this->fontMetrics().height()));
            buttonRect.setBottom(this->rect().bottom());

            for (int i = 0; i < m_tabWidths.count(); i++) {
                buttonRect.setLeft(x);
                buttonRect.setRight(x + m_tabWidths.at(i));

                buttonRect.adjust(1, 0, 0, -1);

                if (buttonRect.contains(e->pos())) {
                    if (i != m_stackedWidget->currentIndex()) {
                        if (!m_invalidTabRect.isValid() || (m_invalidTabRect.isValid() && (!m_invalidTabRect.contains(e->pos())))) {

                            const int oldIndex = m_stackedWidget->currentIndex();

                            std::swap(m_paneList[m_stackedWidget->currentIndex()], m_paneList[i]);
                            // m_paneList.swap(m_stackedWidget->currentIndex(), i);
                            m_stackedWidget->insertWidget(i, m_stackedWidget->currentWidget());
                            m_stackedWidget->setCurrentIndex(i);

                            update();

                            calculateButtonsRectangles();

                            const QRect newRect = getButtonRect(i);

                            if (newRect.contains(e->pos())) {
                                m_invalidTabRect = QRect();
                            }
                            else {
                                if (i < oldIndex) {
                                    m_invalidTabRect = getButtonRect(i + 1);
                                    m_invalidTabRect.setLeft(newRect.right());
                                }
                                else {
                                    m_invalidTabRect = getButtonRect(i - 1);
                                    m_invalidTabRect.setRight(newRect.left());
                                }
                            }

                            return;
                        }
                    }
                    else {
                        m_invalidTabRect = QRect();
                    }
                }

                x += m_tabWidths.at(i);
            }
        }
    }
    else {

        const QPoint newPos = this->mapToGlobal(e->pos());

        const QPoint deltaPos = newPos - m_initialPos;

        m_draggedPane->move(m_draggedPane->pos() + deltaPos);

        if (m_draggedPane->floatingGlow()) {
            m_draggedPane->floatingGlow()->update();
        }

        m_initialPos = newPos;

        dockingManager()->floatingPaneMoved(m_draggedPane, newPos);
    }
}

void DockingPaneTabbedContainer::resizeEvent(QResizeEvent*)
{
    updateMargins();
}

void DockingPaneTabbedContainer::onStartDragTitle(QPoint pos)
{
    m_dockingManager->floatingPaneStartMove(this, pos);

    m_initialPos = pos;
}

void DockingPaneTabbedContainer::onEndDragTitle(QPoint pos)
{
    m_dockingManager->floatingPaneEndMove(this, pos);
}

void DockingPaneTabbedContainer::onMoveDragTitle(QPoint pos)
{
    QPoint deltaPos = pos - m_initialPos;

    if (state() == DockingPaneBase::Floating) {
        move(this->pos() + deltaPos);

        if (m_floatingGlow) {
            m_floatingGlow->update();
        }

        m_initialPos = pos;

        m_dockingManager->floatingPaneMoved(this, pos);
    }
    else {
        double trueLength = sqrt(pow(deltaPos.x(), 2) + pow(deltaPos.y(), 2));

        if (trueLength > 5) {
            floatPane(deltaPos);

            m_initialPos = pos;

            m_dockingManager->floatingPaneStartMove(this, pos);

            // floatPane() rebuilt the native window, releasing the mouse grab; re-grab to continue the drag.
            m_titleWidget->reacquireGrab();
        }
    }
}

void DockingPaneTabbedContainer::onStartDragFlyoutTitle(QPoint pos)
{
    m_draggedPane = nullptr;

    dockingManager()->floatingPaneStartMove(m_flyoutWidget->pane(), pos);

    m_initialPos = pos;

    m_draggingFlyout = false;
}

void DockingPaneTabbedContainer::onEndDragFlyoutTitle(QPoint pos)
{
    dockingManager()->floatingPaneEndMove(m_flyoutWidget->pane(), pos);

    if (m_paneList.count() <= 1) {
        restoreChildWidgets();

        if (!m_paneList.isEmpty()) {
            dockingManager()->updateAutohideButton(this, m_paneList.at(0), m_paneList.at(0), m_paneList.at(0));
        }

        m_paneList.clear();

        m_draggedPane = nullptr;

        m_flyoutWidget->endDrag();
        m_flyoutWidget = nullptr;

        hide();

        dockingManager()->deletePane(this);

        // deletePane(this) has scheduled this object for destruction; do not access members afterwards.
        return;
    }

    m_draggedPane = nullptr;

    m_flyoutWidget->endDrag();

    m_flyoutWidget = nullptr;
}

void DockingPaneTabbedContainer::onMoveDragFlyoutTitle(QPoint pos)
{
    QPoint deltaPos = pos - m_initialPos;

    if (m_draggedPane) {
        m_draggedPane->move(m_draggedPane->pos() + deltaPos);

        if (m_draggedPane->floatingGlow()) {
            m_draggedPane->floatingGlow()->update();
        }

        m_initialPos = pos;

        dockingManager()->floatingPaneMoved(m_draggedPane, pos);
    }
    else {
        const double trueLength = sqrt(pow(deltaPos.x(), 2) + pow(deltaPos.y(), 2));

        if (trueLength > 5) {
            QWidget*    clientWidget = m_flyoutWidget->clientWidget();
            const QSize size         = m_flyoutWidget->paneRect().size();

            deltaPos = m_flyoutWidget->mapFromGlobal(m_initialPos);

            const QPoint top_left_pos = m_flyoutWidget->paneRect().topLeft();

            m_flyoutWidget->beginDrag();

            m_draggedPane = m_flyoutWidget->pane();

            m_draggedPane->setClientWidget(clientWidget);

            m_paneList.removeOne(m_draggedPane);
            m_stackedWidget->removeWidget(m_draggedPane->clientWidget());

            updateMargins();

            update();

            if (!m_paneList.isEmpty()) {
                const int idx = m_stackedWidget->currentIndex();
                setName(m_paneList.at(idx < m_paneList.count() ? idx : 0)->name());
            }

            dockingManager()->removePinnedButton(this, m_draggedPane);

            m_draggedPane->move(top_left_pos);

            m_draggedPane->floatPane(-deltaPos);

            m_draggedPane->resize(size);

            m_initialPos = top_left_pos;

            dockingManager()->floatingPaneStartMove(m_draggedPane, top_left_pos);

            // The flyout is hidden and the mouse grab was released with it, so
            // moveDragFlyoutTitle will not fire again; the dragged pane's title
            // takes over the grab so the drag continues after floating.
            m_draggedPane->continueDrag(top_left_pos);
        }
    }
}

void DockingPaneTabbedContainer::onCloseButtonClicked()
{
    int currentIndex = m_stackedWidget->currentIndex();

    if ((currentIndex < 0) || (currentIndex >= m_paneList.count())) {
        return;
    }

    closePane(m_paneList.at(currentIndex));
}

void DockingPaneTabbedContainer::onPinButtonClicked()
{
    m_dockingManager->hidePane(this);
}

void DockingPaneTabbedContainer::onUnpinContainer()
{
    m_flyoutWidget->close();

    dockingManager()->unpinPane(this);

    m_flyoutWidget = nullptr;
}

void DockingPaneTabbedContainer::onCloseContainer()
{
    QWidget*              clientWidget = m_flyoutWidget->clientWidget();
    DockingPaneContainer* pane         = m_flyoutWidget->pane();

    m_flyoutWidget->beginDrag();

    pane->setClientWidget(clientWidget);

    m_paneList.removeOne(pane);
    m_stackedWidget->removeWidget(pane->clientWidget());

    dockingManager()->removePinnedButton(this, pane);

    // The pane left the group, so it must stop claiming Tabbed: showPane() (and the host's
    // own restore path) treat Tabbed as visible and early-return, which left a pane that
    // belongs to no group and could never be displayed again. Mirrors closePinnedPane().
    pane->setState(DockingPaneBase::Hidden);

    if (m_paneList.isEmpty()) {
        // All panes closed — delete this tabbed container
        m_flyoutWidget->endDrag();
        m_flyoutWidget = nullptr;
        hide();
        dockingManager()->deletePane(this);
        return;
    }

    updateMargins();
    update();

    setName(m_paneList.at(qBound(0, m_stackedWidget->currentIndex(), m_paneList.count() - 1))->name());

    if (m_paneList.count() <= 1) {
        restoreChildWidgets();

        dockingManager()->updateAutohideButton(this, m_paneList.at(0), m_paneList.at(0), m_paneList.at(0));

        m_paneList.at(0)->setState(DockingPaneBase::Pinned);

        // Detach the flyout before this group dies: otherwise the manager keeps a hidden
        // flyout whose m_container points at the deleted group. Mirrors the empty branch.
        m_flyoutWidget->endDrag();
        m_flyoutWidget = nullptr;

        m_paneList.clear();

        hide();

        dockingManager()->deletePane(this);

        // Note: deletePane(this) destroys this object;
        // flyout cleanup was handled before the delete
        return;
    }

    m_flyoutWidget->endDrag();
    m_flyoutWidget = nullptr;
}

void DockingPaneTabbedContainer::onFocusChanged(QWidget*, QWidget* now)
{
    this->setActivePane(this->isAncestorOf(now));

    if (now == m_stackedWidget) {
        if (m_stackedWidget->currentWidget()) {
            m_stackedWidget->currentWidget()->setFocus();
        }
    }
}

void DockingPaneTabbedContainer::calculateButtonsRectangles()
{
    constexpr int tabGap = 5;
    int           i;

    const QFontMetrics fm = this->fontMetrics();

    m_tabWidths.clear();

    if (m_paneList.isEmpty()) {
        return;
    }

    const int availableWidth = this->rect().width();

    const int currentIndex = m_stackedWidget->currentIndex();

    if (currentIndex == 0) {
        const int selectedWidth = (fm.horizontalAdvance(m_paneList.at(currentIndex)->name()) + (tabGap * 2));
        const int spaceAfter    = availableWidth - selectedWidth;
        int       requiredSpace = 0;

        for (i = 1; i < m_paneList.count(); i++) {
            requiredSpace += fm.horizontalAdvance(m_paneList.at(i)->name()) + (tabGap * 2);
        }

        m_tabWidths.append(selectedWidth);

        if (requiredSpace > spaceAfter) {

            if (m_paneList.count() > 1) {
                const int itemSpace = spaceAfter / (m_paneList.count() - 1);

                for (i = 1; i < m_paneList.count(); i++) {
                    m_tabWidths.append(itemSpace);
                }
            }
        }
        else {
            for (i = 1; i < m_paneList.count(); i++) {
                m_tabWidths.append(fm.horizontalAdvance(m_paneList.at(i)->name()) + (tabGap * 2));
            }
        }

        return;
    }

    if (m_stackedWidget->currentIndex() == m_stackedWidget->count() - 1) {
        const int selectedWidth = (fm.horizontalAdvance(m_paneList.at(currentIndex)->name()) + (tabGap * 2));
        const int spaceBefore   = availableWidth - selectedWidth;
        int       requiredSpace = 0;

        for (i = 0; i < m_paneList.count() - 1; i++) {
            requiredSpace += fm.horizontalAdvance(m_paneList.at(i)->name()) + (tabGap * 2);
        }

        if (requiredSpace > spaceBefore) {

            const int itemSpace = spaceBefore / (m_paneList.count() - 1);

            for (i = 0; i < m_paneList.count() - 1; i++) {
                m_tabWidths.append(itemSpace);
            }
        }
        else {
            for (i = 0; i < m_paneList.count() - 1; i++) {
                m_tabWidths.append(fm.horizontalAdvance(m_paneList.at(i)->name()) + (tabGap * 2));
            }
        }

        m_tabWidths.append(selectedWidth);

        return;
    }

    const int selectedWidth    = (fm.horizontalAdvance(m_paneList.at(currentIndex)->name()) + (tabGap * 2));
    const int spaceBeforeAfter = availableWidth - selectedWidth;
    int       requiredSpace    = 0;

    for (i = 0; i < m_paneList.count(); i++) {
        if (i != currentIndex) {
            requiredSpace += fm.horizontalAdvance(m_paneList.at(i)->name()) + (tabGap * 2);
        }
    }

    if (requiredSpace > spaceBeforeAfter) {

        const int itemSpace = spaceBeforeAfter / (m_paneList.count() - 1);

        for (i = 0; i < m_paneList.count(); i++) {
            if (i == currentIndex) {
                m_tabWidths.append(selectedWidth);
            }
            else {
                m_tabWidths.append(itemSpace);
            }
        }
    }
    else {
        for (i = 0; i < m_paneList.count(); i++) {
            if (i == currentIndex) {
                m_tabWidths.append(selectedWidth);
            }
            else {
                m_tabWidths.append(fm.horizontalAdvance(m_paneList.at(i)->name()) + (tabGap * 2));
            }
        }
    }
}

QRect DockingPaneTabbedContainer::getButtonRect(int pos)
{
    QRect buttonRect;
    int   x = 0;

    buttonRect.setTop(this->rect().bottom() - (5 + this->fontMetrics().height()));
    buttonRect.setBottom(this->rect().bottom());

    for (int i = 0; i < m_tabWidths.count(); i++) {
        buttonRect.setLeft(x);
        buttonRect.setRight(x + m_tabWidths.at(i));

        if (i == pos) {
            return (buttonRect);
        }

        x += m_tabWidths.at(i);
    }

    return (QRect());
}

void DockingPaneTabbedContainer::updateMargins()
{
    int framePixels = 1;
    int tabSize     = 0;

    if (m_paneList.count() > 1) {
        tabSize = 5 + this->fontMetrics().height();
    }

    if (state() == DockingPaneBase::Floating) {
        framePixels++;
    }

    this->layout()->setContentsMargins(framePixels, framePixels, framePixels, tabSize + framePixels);
}

void DockingPaneTabbedContainer::syncFeaturesFromCurrentPane()
{
    int idx = m_stackedWidget->currentIndex();
    if (idx < 0 || idx >= m_paneList.count())
        return;

    DockingPaneContainer* child = m_paneList.at(idx);
    setClosable(child->isClosable());
}
