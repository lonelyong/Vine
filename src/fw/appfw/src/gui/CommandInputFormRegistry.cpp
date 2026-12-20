#include <vine/appfw/gui/CommandInputFormRegistry.hpp>

#include <exception>
#include <map>
#include <utility>

#include <vine/logging/Log.hpp>

#include <vine/appfw/gui/CommandInputForm.hpp>

VN_APPFWGUI_NS_BEGIN

struct CommandInputFormRegistry::Impl {
    /// Canonical command name -> the factory that builds its form. A `std::map` keeps the table ordered and refuses a
    /// duplicate through `emplace`.
    std::map<String, Factory> factories;
};

CommandInputFormRegistry::CommandInputFormRegistry()
  : d(std::make_unique<Impl>())
{}

CommandInputFormRegistry::~CommandInputFormRegistry() = default;

bool CommandInputFormRegistry::registerForm(const String& command, Factory factory)
{
    if (command.empty()) {
        VN_LOGW("Cannot register an input form without a command name");
        return false;
    }
    if (!factory) {
        VN_LOGW("Cannot register a null input-form factory for '{}'", command.as_std_str());
        return false;
    }

    const auto [it, inserted] = d->factories.emplace(command, std::move(factory));
    if (!inserted) {
        // A form is that command's policy, not a stack: a second registration is a defect, not an override.
        VN_LOGW("An input form is already registered for '{}'; refusing the second one", command.as_std_str());
        return false;
    }
    return true;
}

bool CommandInputFormRegistry::unregisterForm(const String& command)
{
    return d->factories.erase(command) != 0;
}

bool CommandInputFormRegistry::hasForm(const String& command) const
{
    return d->factories.find(command) != d->factories.end();
}

std::unique_ptr<CommandInputForm> CommandInputFormRegistry::createForm(const vn::appfw::CommandInputRequest& request) const
{
    const auto it = d->factories.find(request.command);
    if (it == d->factories.end()) {
        return nullptr;
    }

    // A factory builds widgets and may fail; the read must not be left parked on an exception that escaped a Qt slot, so
    // it is caught here and the collector falls back to the generated form.
    try {
        return it->second(request);
    }
    catch (const std::exception& e) {
        VN_LOGW("The input form of '{}' threw while being built: {}", request.command.as_std_str(), e.what());
        return nullptr;
    }
    catch (...) {
        VN_LOGW("The input form of '{}' threw while being built", request.command.as_std_str());
        return nullptr;
    }
}

VN_APPFWGUI_NS_END
