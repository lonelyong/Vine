#include "ListConfigCommand.hpp"

#include <sstream>
#include <string>
#include <vector>

#include <vine/appfw/Application.hpp>
#include <vine/appfw/ConfigCategory.hpp>
#include <vine/appfw/ConfigGroup.hpp>
#include <vine/appfw/ConfigItem.hpp>
#include <vine/appfw/ConfigManager.hpp>
#include <vine/appfw/ConfigRegistry.hpp>
#include <vine/appfw/UserIO.hpp>

#include "ListSupport.hpp"

namespace vn::app_shell
{

VN_OBJECT_META_IMPL(ListConfigCommand, vn::appfw::Command)

namespace
{

/**
 * @brief Renders one number without trailing zeros (the listing's spelling of an int or a double).
 */
template <typename TValue>
String numberText(TValue value)
{
    std::ostringstream stream;
    stream << value;
    return String::fromUtf8(stream.str());
}

/**
 * @brief Returns the value currently in effect for one item, rendered as text.
 *
 * @details
 * - The item's declared type selects the getter; a choice may be stored as text, an int or a double, so the three are
 *   tried in that order (the settings window resolves a choice the same way).
 * - A key with neither a stored value nor a default prints as empty; the item is still listed, because "registered but
 *   unset" is a fact a console caller is asking for.
 */
String valueText(const vn::appfw::ConfigManager& config, const vn::appfw::ConfigItem& item)
{
    using vn::appfw::ConfigItemType;

    switch (item.type()) {
    case ConfigItemType::String: return config.getString(item.key()).value_or(String{});
    case ConfigItemType::Bool:
        return config.getBool(item.key()).value_or(false) ? vn::appfw::translate("app_shell", "true")
                                                          : vn::appfw::translate("app_shell", "false");
    case ConfigItemType::Int: return numberText(config.getInt(item.key()).value_or(0));
    case ConfigItemType::Double: return numberText(config.getDouble(item.key()).value_or(0.0));
    case ConfigItemType::Choice: {
        if (const auto text = config.getString(item.key()); text.has_value()) {
            return *text;
        }
        if (const auto integer = config.getInt(item.key()); integer.has_value()) {
            return numberText(*integer);
        }
        if (const auto number = config.getDouble(item.key()); number.has_value()) {
            return numberText(*number);
        }
        return {};
    }
    }
    return {};
}

} // namespace

std::vector<vn::appfw::CommandParameterSet> ListConfigCommand::parameterSets() const
{
    return { detail::filterParameterSet(
        vn::appfw::translate("app_shell", "Text to match in a configuration key or label (case-insensitive)")) };
}

std::vector<vn::appfw::CommandOutput> ListConfigCommand::outputs() const
{
    return { vn::appfw::CommandOutput{ .name = u8"count", .kind = vn::appfw::CommandParameterKind::Integer } };
}

vn::async::Task<vn::appfw::CommandResult> ListConfigCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    auto* app      = context ? context->application() : nullptr;
    auto* registry = app ? app->configRegistry() : nullptr;
    auto* config   = app ? app->configManager() : nullptr;
    auto* io       = app ? app->userIO() : nullptr;
    if (registry == nullptr || config == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed,
                                           vn::appfw::translate("app_shell", "The configuration is not ready"));
    }

    const String filter  = context->arguments().value<String>(u8"filter").value_or(String{});
    int          shown   = 0;
    if (io != nullptr) {
        for (const vn::appfw::ConfigCategory* category : registry->categories()) {
            for (const vn::appfw::ConfigGroup* group : category->groups()) {
                for (const vn::appfw::ConfigItem* item : group->items()) {
                    if (item == nullptr || !detail::matchesFilter(filter, { item->key(), item->label() })) {
                        continue;
                    }
                    io->putString(item->key() + String(u8" = ") + valueText(*config, *item));
                    ++shown;
                }
            }
        }
        if (shown == 0) {
            io->putString(filter.empty() ? vn::appfw::translate("app_shell", "No setting is registered")
                                         : vn::appfw::translate("app_shell", "No setting matches '") + filter + String(u8"'"));
        }
    }

    vn::appfw::CommandResult result(vn::appfw::CommandStatus::Success);
    result.setOutput(u8"count", vn::appfw::CommandValue(shown));
    co_return result;
}

} // namespace vn::app_shell
