#include <vine/appfw/gui/CommandTarget.hpp>

#include <optional>
#include <utility>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/gui/CommandParameterDialog.hpp>

VN_APPFWGUI_NS_BEGIN

void executeCommandFromUi(const String& command)
{
    if (command.empty()) {
        return;
    }

    vn::appfw::Application*       app     = vn::appfw::Application::current();
    vn::appfw::CommandManager*    manager = app != nullptr ? app->commandManager() : nullptr;
    if (manager == nullptr) {
        return;
    }

    MainWindow*                       window = MainWindow::current();
    const vn::appfw::CommandTarget     target = resolveCommandTarget(window);

    // The declaration is read without instantiating the command (R9 of appfw-command-arguments.md), and an
    // unregistered name keeps the old path so dispatch reports it instead of this function staying silent.
    std::optional<std::vector<vn::appfw::CommandParameterSet>> sets = manager->commandParameters(command);
    if (!sets.has_value() || sets->empty()) {
        manager->executeDetached(command, target);
        return;
    }

    CommandParameterDialog form(window);
    form.setDeclaration(manager->commandDescription(command).value_or(command), std::move(*sets));

    const std::optional<vn::appfw::CommandArguments> arguments = form.ask();
    if (!arguments.has_value()) {
        // Cancelled: nothing is dispatched, and an empty call is not what the user meant either.
        return;
    }
    manager->executeDetached(command, *arguments, target);
}

VN_APPFWGUI_NS_END
