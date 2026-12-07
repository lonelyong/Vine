#include <vine/appfw/gui/CommandTarget.hpp>

#include <optional>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Translation.hpp>
#include <vine/appfw/UserIO.hpp>
#include <vine/appfw/gui/Backstage.hpp>
#include <vine/async/DetachedTask.hpp>

VN_APPFWGUI_NS_BEGIN

namespace
{

/// What one UI dispatch needs after the shared checks passed.
struct UiDispatch {
    vn::appfw::CommandManager* manager{ nullptr };
    vn::appfw::UserIO*         io{ nullptr };
};

/**
 * @brief The checks and the Backstage exit every UI dispatch performs; empty when nothing may run.
 *
 * @details
 * - ONE interaction slot, one rule: this entry asks the slot itself, not "is something running". A command that is
 *   merely running touches no interaction, so a second click is dispatched and the serialization gate decides - which
 *   is the busy policy: document work waits, a view/file command runs beside it
 *   (ADR-2026-12-05-one-foreground-task-and-a-busy-policy.md). A slot that IS busy would refuse the second read three
 *   steps away and surface as "Command cancelled", so it is answered here, where the reason is visible.
 * - Running a command leaves the Backstage, before it runs: the command may open its own window (a form, a picker, a
 *   dock), and that window belongs on the main window - not under an overlay the user then has to dismiss by hand.
 *   Closing afterwards instead would hand activation back to the main window and could raise it over what the command
 *   has just shown. A command that wants the Backstage asks for it explicitly (the shell's About opens its page), so
 *   its open() comes after this point and wins.
 */
std::optional<UiDispatch> beginUiDispatch(const String& command)
{
    if (command.empty()) {
        return std::nullopt;
    }

    vn::appfw::Application*    app     = vn::appfw::Application::current();
    vn::appfw::CommandManager* manager = app != nullptr ? app->commandManager() : nullptr;
    vn::appfw::UserIO*         io      = app != nullptr ? app->userIO() : nullptr;
    if (manager == nullptr || io == nullptr) {
        return std::nullopt;
    }

    if (io->hasPendingInput()) {
        static_cast<void>(io->putString(vn::appfw::translate("appfw", "A command is waiting for your input; finish it first")));
        return std::nullopt;
    }

    if (auto* window = MainWindow::current(); window != nullptr) {
        if (auto* backstage = window->backstage(); backstage != nullptr && backstage->isOpen()) {
            backstage->close();
        }
    }

    return UiDispatch{ manager, io };
}

} // namespace

void executeCommandFromUi(const String& command)
{
    const std::optional<UiDispatch> dispatch = beginUiDispatch(command);
    if (!dispatch.has_value()) {
        return;
    }
    vn::appfw::CommandManager* manager = dispatch->manager;
    vn::appfw::UserIO*         io      = dispatch->io;

    const vn::appfw::CommandTarget target = resolveCommandTarget(MainWindow::current());

    // The declaration is read without instantiating the command (R9 of appfw-command-arguments.md), and an
    // unregistered name keeps the old path so dispatch reports it instead of this function staying silent.
    std::optional<std::vector<vn::appfw::CommandParameterSet>> sets = manager->commandParameters(command);
    if (!sets.has_value() || sets->empty()) {
        manager->executeDetached(command, target);
        return;
    }

    // One collector for every host: the visual I/O opens its modeless form, a console host prompts item by item.
    // This entry does not build a form or run a nested event loop, so the click returns while the user fills it in.
    const String title = manager->commandDescription(command).value_or(command);
    [](vn::appfw::UserIO* user_io, vn::appfw::CommandManager* commands, String name, String prompt,
       vn::appfw::CommandTarget where, std::vector<vn::appfw::CommandParameterSet> declaration) -> vn::async::DetachedTask {
        const auto arguments = co_await user_io->readInputAsync(name, prompt, declaration);
        if (!arguments.has_value()) {
            // Cancelled, or another read already owns the interaction slot: an empty call is not what the user meant.
            co_return;
        }
        commands->executeDetached(name, *arguments, where);
    }(io, manager, command, title, target, std::move(*sets));
}

void executeCommandFromUi(const String& command, const CommandArguments& values)
{
    const std::optional<UiDispatch> dispatch = beginUiDispatch(command);
    if (!dispatch.has_value()) {
        return;
    }

    // The entry states what a form would have collected; the dispatch validator decides whether the call fits (no
    // second grammar, no second "what is allowed" rule).
    dispatch->manager->executeDetached(command, values, resolveCommandTarget(MainWindow::current()));
}

VN_APPFWGUI_NS_END
