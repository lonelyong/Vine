#include <vine/appfw/gui/RibbonButton.hpp>

#include <algorithm>
#include <optional>
#include <utility>

#include <QAction>
#include <QApplication>
#include <QIcon>
#include <QPalette>
#include <QSize>
#include <QToolButton>
#include <SARibbon.h>

#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/RibbonAction.hpp>

#include "CommandBinding.hpp"
#include "ControlData.hpp"
#include "TextConversion.hpp"

VN_APPFWGUI_NS_BEGIN

namespace
{

Qt::ToolButtonStyle toQtStyle(RibbonButtonStyle s)
{
    switch (s) {
    case RibbonButtonStyle::IconOnly: return Qt::ToolButtonIconOnly;
    case RibbonButtonStyle::TextOnly: return Qt::ToolButtonTextOnly;
    case RibbonButtonStyle::TextBesideIcon: return Qt::ToolButtonTextBesideIcon;
    case RibbonButtonStyle::TextUnderIcon: return Qt::ToolButtonTextUnderIcon;
    }

    return Qt::ToolButtonIconOnly;
}

RibbonButtonStyle fromQtStyle(Qt::ToolButtonStyle s)
{
    switch (s) {
    case Qt::ToolButtonTextOnly: return RibbonButtonStyle::TextOnly;
    case Qt::ToolButtonTextBesideIcon: return RibbonButtonStyle::TextBesideIcon;
    case Qt::ToolButtonTextUnderIcon: return RibbonButtonStyle::TextUnderIcon;
    default: break;
    }

    return RibbonButtonStyle::IconOnly;
}

} // namespace

VN_OBJECT_META_IMPL(RibbonButton, Control)

struct RibbonButton::Impl : public ControlData {
    void*          user       = nullptr;
    RibbonItemSize buttonSize = RibbonItemSize::Small;

    /// Whether the binding's last answer leaves the button on its surface.
    bool shown = true;
    /// Called by the group that owns the button after its shown state changed.
    std::function<void()> shown_hook;

    /// Keeps the button in step with the command setCommand() names (enabled/tooltip/checked).
    detail::CommandBinding binding;

    /**
     * @brief Drop-down menu entry (ordered): item == nullptr means a separator.
     */
    struct Entry {
        RibbonAction* item = nullptr;
    };

    std::vector<Entry>    entries;    // ordered entries (items/separators)
    std::vector<QAction*> separators; // separator QActions created by this button (freed on rebuild)
    SARibbonMenu*         menu = nullptr;
    EventArgs             clickedArgs;
};

RibbonButton::RibbonButton()
  : Control(new Impl(), new SARibbonToolButton(static_cast<QWidget*>(nullptr)))
{
    auto* btn = impl<SARibbonToolButton>();

    if (btn) {
        // Bridge the Qt clicked signal to the framework's `clicked` event.
        QObject::connect(btn, &QToolButton::clicked, [this](bool) { clicked.trigger(*this, dptr()->clickedArgs); });
    }

    // When a command is configured, execute it on click so simple command
    // buttons do not need a manually bound callback. detach() because this is the
    // widget wiring its own signal: the subscription lasts as long as the widget.
    clicked
        .connect([](RibbonButton& self, EventArgs&) {
            // Same rule as RibbonAction: the target is resolved at dispatch, and a command that declares parameters
            // is asked for them through the form its declaration generates.
            executeCommandFromUi(self.command());

            // A checkable native button toggles ITSELF on the click, before anything asks whether the command ran. The
            // item is a view of the command's state, so the answer is re-read here: a click the framework refuses (the
            // gate, the interaction slot) then leaves the button where the command actually is, and an accepted one
            // shows the state the command just applied.
            self.dptr()->binding.refresh();
        })
        .detach();

    // A command button is a view of its command: one place derives shown/enabled/tooltip/checked, shared with
    // RibbonAction. `shown` is the binding's answer for this button's `CommandRefusalPolicy` (`appfw-command-binding.md`
    // 2.12, `robotstudio.md` 2.41): a refusal the document cannot outlive may be hidden, every other one greys.
    dptr()->binding.attach(
        [this](bool shown, bool enabled, const String& tip, std::optional<bool> checked) {
            auto* btn = impl<SARibbonToolButton>();
            if (!btn) {
                return;
            }

            const bool shown_changed = dptr()->shown != shown;
            dptr()->shown            = shown;

            // Through the control, not the widget: a button whose command settles before its panel owns it must not be
            // shown as a window (`Control::setVisible` keeps the request until the button is attached).
            setVisible(shown);
            btn->setEnabled(enabled);

            // The ribbon stylesheet resolves a single colour for the button text without a :disabled rule, which makes a
            // greyed command read like an enabled one. Put the application palette's disabled text colour back on the
            // disabled group so a command item visibly dims with its icon (`SvgIconEngine` fades `Disabled` too).
            const QColor disabled_text = QApplication::palette().color(QPalette::Disabled, QPalette::ButtonText);
            if (btn->palette().color(QPalette::Disabled, QPalette::ButtonText) != disabled_text) {
                QPalette palette = btn->palette();
                palette.setColor(QPalette::Disabled, QPalette::ButtonText, disabled_text);
                btn->setPalette(palette);
            }

            const QString desired = vn::appfw::detail::toQString(tip);
            if (btn->toolTip() != desired) {
                btn->setToolTip(desired);
            }

            if (checked.has_value()) {
                btn->setCheckable(true);
                btn->setChecked(*checked);
            }

            // A group follows its items: hiding the last shown one takes the group's title band with it.
            if (shown_changed && dptr()->shown_hook) {
                dptr()->shown_hook();
            }
        },
        [this] { return tooltip(); });
}

RibbonButton::~RibbonButton()
{
    // The button owns the drop-down items it was handed (clearDropDownItems() returns one to its caller by clearing
    // the entry first). Each item owns its own Impl; the QAction belongs to the menu, which Qt destroys with the
    // button, so deleting the wrapper here closes a lifetime the widget opened.
    for (const Impl::Entry& entry : dptr()->entries) {
        delete entry.item;
    }
}

void RibbonButton::setText(const String& t)
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return;
    btn->setText(vn::appfw::detail::toQString(t));
}

String RibbonButton::text() const
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return {};
    return vn::appfw::detail::fromQString(btn->text());
}

void RibbonButton::setIcon(const Icon& ic)
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return;
    btn->setIcon(ic.value());
}

Icon RibbonButton::icon() const
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return {};
    return Icon(btn->icon());
}

void RibbonButton::setCheckable(bool on)
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return;
    btn->setCheckable(on);
}

bool RibbonButton::isCheckable() const
{
    auto* btn = impl<SARibbonToolButton>();
    return btn && btn->isCheckable();
}

void RibbonButton::setChecked(bool on)
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return;
    btn->setChecked(on);
}

bool RibbonButton::isChecked() const
{
    auto* btn = impl<SARibbonToolButton>();
    return btn && btn->isChecked();
}

void RibbonButton::setButtonSize(RibbonItemSize s)
{
    dptr()->buttonSize = s;

    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return;

    // SARibbon button types only have Large/Small: Medium uses SmallButton,
    // and the medium placeholder is decided by the panel row proportion
    // (RowProportion::Medium).
    btn->setButtonType(s == RibbonItemSize::Large ? SARibbonToolButton::LargeButton : SARibbonToolButton::SmallButton);
}

RibbonItemSize RibbonButton::buttonSize() const
{
    return dptr()->buttonSize;
}

void RibbonButton::setStyle(RibbonButtonStyle s)
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return;
    btn->setToolButtonStyle(toQtStyle(s));
}

RibbonButtonStyle RibbonButton::style() const
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return RibbonButtonStyle::IconOnly;
    return fromQtStyle(btn->toolButtonStyle());
}

void RibbonButton::setLargeIconSize(const Size& s)
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return;
    btn->setLargeIconSize(QSize(s.x, s.y));
}

Size RibbonButton::largeIconSize() const
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return {};
    const QSize qs = btn->largeIconSize();
    return Size(qs.width(), qs.height());
}

void RibbonButton::setSmallIconSize(const Size& s)
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return;
    btn->setSmallIconSize(QSize(s.x, s.y));
}

Size RibbonButton::smallIconSize() const
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return {};
    const QSize qs = btn->smallIconSize();
    return Size(qs.width(), qs.height());
}

void RibbonButton::setWordWrap(bool on)
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return;
    btn->setEnableWordWrap(on);
}

bool RibbonButton::wordWrap() const
{
    auto* btn = impl<SARibbonToolButton>();
    return btn && btn->isEnableWordWrap();
}

void RibbonButton::setIconRightText(bool on)
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn)
        return;
    btn->setEnableIconRightText(on);
}

bool RibbonButton::iconRightText() const
{
    auto* btn = impl<SARibbonToolButton>();
    return btn && btn->isEnableIconRightText();
}

void RibbonButton::addDropDownItem(RibbonAction* item)
{
    if (!item)
        return;

    auto& entries = dptr()->entries;

    for (const auto& e : entries) {
        if (e.item == item) {
            return;
        } // already exists, ignore
    }

    entries.push_back({ item });

    rebuildMenu();
}

void RibbonButton::removeDropDownItem(RibbonAction* item)
{
    if (!item)
        return;

    auto& entries = dptr()->entries;
    auto  it      = std::find_if(entries.begin(), entries.end(), [item](const Impl::Entry& e) { return e.item == item; });

    if (it == entries.end()) {
        return;
    }

    entries.erase(it);

    // Return the item's QAction ownership back to the item (while attached to
    // the menu, the menu holds it); rebuildMenu() removes it from the menu.
    item->setOwnsImpl(true);

    rebuildMenu();
}

void RibbonButton::clearDropDownItems()
{
    auto& entries = dptr()->entries;

    if (entries.empty()) {
        return;
    }

    // Return each item's QAction ownership before clearing.
    for (const auto& e : entries) {
        if (e.item) {
            e.item->setOwnsImpl(true);
        }
    }

    entries.clear();

    rebuildMenu();
}

void RibbonButton::addSeparator()
{
    dptr()->entries.push_back({ nullptr });

    rebuildMenu();
}

size_t RibbonButton::dropDownItemCount() const
{
    // Count only real items; separators are not included
    size_t n = 0;
    for (const auto& e : dptr()->entries) {
        if (e.item) {
            ++n;
        }
    }
    return n;
}

RibbonAction* RibbonButton::dropDownItemAt(size_t i) const
{
    const auto& entries = dptr()->entries;

    size_t idx = 0;
    for (const auto& e : entries) {
        if (!e.item) {
            continue;
        }
        if (idx == i) {
            return e.item;
        }
        ++idx;
    }

    return nullptr;
}

size_t RibbonButton::dropDownEntryCount() const
{
    // Total entries: real items + separators
    return dptr()->entries.size();
}

void RibbonButton::removeDropDownEntryAt(size_t i)
{
    auto& entries = dptr()->entries;

    if (i >= entries.size()) {
        return;
    } // out-of-range guard

    auto it = entries.begin() + i;

    // Return QAction ownership when removing a real item; separators need no
    // handling (owned by this button)
    if (it->item) {
        it->item->setOwnsImpl(true);
    }

    entries.erase(it);

    rebuildMenu();
}

void RibbonButton::setData(void* data)
{
    dptr()->user = data;
}

void* RibbonButton::data() const
{
    return dptr()->user;
}

void RibbonButton::setCommand(const String& command)
{
    dptr()->binding.setCommand(command);
}

String RibbonButton::command() const
{
    return dptr()->binding.command();
}

void RibbonButton::setCheckedProvider(std::function<bool()> provider)
{
    dptr()->binding.setCheckedProvider(std::move(provider));
}

void RibbonButton::setRefusalPolicy(CommandRefusalPolicy policy)
{
    dptr()->binding.setRefusalPolicy(policy);
}

bool RibbonButton::shownByBinding() const
{
    return dptr()->shown;
}

void RibbonButton::setShownHook(std::function<void()> hook)
{
    dptr()->shown_hook = std::move(hook);
}

void RibbonButton::rebuildMenu()
{
    auto* btn = impl<SARibbonToolButton>();
    if (!btn) {
        return;
    }

    auto& entries = dptr()->entries;

    // Free the separator QActions built last time (created by this button, so
    // we must manage them). Though they are children of the menu, after a
    // rebuild they no longer appear in the menu's action list.
    for (QAction* s : dptr()->separators) {
        delete s;
    }
    dptr()->separators.clear();

    if (entries.empty()) {
        if (dptr()->menu) {
            btn->setMenu(nullptr);
            btn->setPopupMode(QToolButton::DelayedPopup);
        }

        return;
    }

    if (!dptr()->menu) {
        dptr()->menu = new SARibbonMenu(btn);
        // Drop-down items are command actions whose tooltip is the command description; menus hide it by default.
        dptr()->menu->setToolTipsVisible(true);
    }

    // Detach all current actions, then rebuild in entry order. Never use
    // QMenu::clear(): it would delete the item's QAction (the item's UIElement
    // also references it).
    for (QAction* a : dptr()->menu->actions()) {
        dptr()->menu->removeAction(a);
    }

    for (const auto& e : entries) {
        if (!e.item) {
            dptr()->separators.push_back(dptr()->menu->addSeparator());
            continue;
        }
        QAction* act = e.item->impl<QAction>();
        if (!act) {
            continue;
        }
        e.item->setOwnsImpl(false); // the menu now owns the action
        dptr()->menu->addAction(act);
    }

    btn->setMenu(dptr()->menu);
    btn->setPopupMode(QToolButton::InstantPopup);
}

inline auto RibbonButton::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto RibbonButton::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END
