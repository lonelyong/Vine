#include <vine/appfw/gui/RibbonAction.hpp>

#include <optional>
#include <utility>

#include <QAction>
#include <QIcon>

#include <vine/appfw/gui/CommandTarget.hpp>

#include "CommandBinding.hpp"
#include "TextConversion.hpp"
#include "UIElementData.hpp"

VN_APPFWGUI_NS_BEGIN

VN_OBJECT_META_IMPL(RibbonAction, UIElement)

namespace
{

/**
 * @brief The native tooltip text for a wrapper tooltip.
 *
 * @details
 * - `QAction::toolTip()` falls back to the action text when the property is empty, which would read as a
 *   caller-owned tooltip to `CommandBinding`; a single blank keeps the native tooltip blank for an empty
 *   description while `tooltip()` remains the empty contract value.
 *
 * @param tip Tooltip text owned by the wrapper.
 * @return Native tooltip string; a single space when @p tip is empty.
 */
QString nativeTooltip(const String& tip)
{
    return tip.empty() ? QStringLiteral(" ") : vn::appfw::detail::toQString(tip);
}

} // namespace

struct RibbonAction::Impl : public UIElementData {
    void*     user = nullptr;
    EventArgs triggeredArgs;

    /// The values this entry sends when it is one call; `has_arguments` tells "none stated" from "an empty set".
    CommandArguments arguments;
    bool             has_arguments = false;

    /// The action's tooltip as set through this wrapper or written by the binding. QAction::toolTip() falls back to
    /// the action text when no tooltip was set, which would read as a caller-owned tooltip to CommandBinding, so the
    /// binding's tooltip ownership is tracked here instead.
    String tooltip_text;

    /// Keeps the action in step with the command setCommand() names (enabled/tooltip/checked).
    detail::CommandBinding binding;
};

RibbonAction::RibbonAction()
  : UIElement(new Impl(), new QAction(nullptr))
{
    auto* act = impl<QAction>();

    if (act) {
        // Bridge the Qt triggered signal to the framework's `triggered` event.
        QObject::connect(act, &QAction::triggered, [this](bool) { triggered.trigger(*this, dptr()->triggeredArgs); });
    }

    // When a command is configured, execute it when the action is triggered.
    // detach(): this is the widget wiring its own signal, so the subscription should last
    // exactly as long as the widget does.
    triggered
        .connect([](RibbonAction& self, EventArgs&) {
            // Resolve at dispatch and carry it: a ribbon control belongs to one window, so the window that is current
            // here is the one whose view the command acts on (single window today; the initiator's own window once
            // there are several). An entry that states its values sends them; one that does not asks for them through
            // the generated form.
            if (self.hasArguments()) {
                executeCommandFromUi(self.command(), self.arguments());
            }
            else {
                executeCommandFromUi(self.command());
            }

            // A checkable action toggles ITSELF when it is triggered. The entry is a view of the command's state, so
            // the answer is re-read here: a refused click (the gate, the interaction slot) cannot leave a menu entry
            // showing a state the command never reached.
            self.dptr()->binding.refresh();
        })
        .detach();

    // A command action is a view of its command (menu entries and Backstage items included): derive its state here.
    // `shown` is honoured where the native action controls its row (a menu drops a hidden action); the Backstage builds
    // its own item widgets, and no Backstage item asks for `CommandRefusalPolicy::Hide` today.
    dptr()->binding.attach(
        [this](bool shown, bool enabled, const String& tip, std::optional<bool> checked) {
            auto* act = impl<QAction>();
            if (!act) {
                return;
            }
            act->setVisible(shown);
            act->setEnabled(enabled);

            const QString desired = nativeTooltip(tip);
            if (act->toolTip() != desired) {
                act->setToolTip(desired);
            }
            dptr()->tooltip_text = tip;

            if (checked.has_value()) {
                act->setCheckable(true);
                act->setChecked(*checked);
            }
        },
        [this] { return tooltip(); });
}

RibbonAction::~RibbonAction()
{
    // d is deleted by UIElement
}

void RibbonAction::setText(const String& t)
{
    auto* act = impl<QAction>();
    if (!act)
        return;
    act->setText(vn::appfw::detail::toQString(t));
}

String RibbonAction::text() const
{
    auto* act = impl<QAction>();
    if (!act)
        return {};
    return vn::appfw::detail::fromQString(act->text());
}

void RibbonAction::setIcon(const Icon& ic)
{
    auto* act = impl<QAction>();
    if (!act)
        return;
    act->setIcon(ic.value());
}

Icon RibbonAction::icon() const
{
    auto* act = impl<QAction>();
    if (!act)
        return {};
    return Icon(act->icon());
}

void RibbonAction::setTooltip(const String& t)
{
    auto* act = impl<QAction>();
    if (!act)
        return;
    dptr()->tooltip_text = t;
    act->setToolTip(nativeTooltip(t));
}

String RibbonAction::tooltip() const
{
    auto* act = impl<QAction>();
    if (!act)
        return {};
    return dptr()->tooltip_text;
}

void RibbonAction::setEnabled(bool on)
{
    auto* act = impl<QAction>();
    if (!act)
        return;
    act->setEnabled(on);
}

bool RibbonAction::isEnabled() const
{
    auto* act = impl<QAction>();
    return act && act->isEnabled();
}

void RibbonAction::setCheckable(bool on)
{
    auto* act = impl<QAction>();
    if (!act)
        return;
    act->setCheckable(on);
}

bool RibbonAction::isCheckable() const
{
    auto* act = impl<QAction>();
    return act && act->isCheckable();
}

void RibbonAction::setChecked(bool on)
{
    auto* act = impl<QAction>();
    if (!act)
        return;
    act->setChecked(on);
}

bool RibbonAction::isChecked() const
{
    auto* act = impl<QAction>();
    return act && act->isChecked();
}

void RibbonAction::setData(void* data)
{
    dptr()->user = data;
}

void* RibbonAction::data() const
{
    return dptr()->user;
}

void RibbonAction::setCommand(const String& command)
{
    dptr()->binding.setCommand(command);
    dptr()->arguments     = {};
    dptr()->has_arguments = false;
}

void RibbonAction::setCommand(const String& command, CommandArguments arguments)
{
    dptr()->binding.setCommand(command);
    dptr()->arguments     = std::move(arguments);
    dptr()->has_arguments = true;
}

String RibbonAction::command() const
{
    return dptr()->binding.command();
}

bool RibbonAction::hasArguments() const
{
    return dptr()->has_arguments;
}

const CommandArguments& RibbonAction::arguments() const
{
    return dptr()->arguments;
}

void RibbonAction::setCheckedProvider(std::function<bool()> provider)
{
    dptr()->binding.setCheckedProvider(std::move(provider));
}

inline auto RibbonAction::dptr() -> Impl*
{
    return static_cast<Impl*>(UIElement::d);
}

inline auto RibbonAction::dptr() const -> const Impl*
{
    return static_cast<const Impl*>(UIElement::d);
}

VN_APPFWGUI_NS_END
