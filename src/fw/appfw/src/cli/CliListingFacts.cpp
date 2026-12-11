#include "CliListingFacts.hpp"

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

namespace detail
{

std::string pathText(const std::filesystem::path& path)
{
    return String(path.u8string()).as_std_str();
}

std::string hostKindName(HostKind kind)
{
    switch (kind) {
    case HostKind::Unspecified: return "unspecified";
    case HostKind::Desktop: return "desktop";
    case HostKind::Console: return "console";
    case HostKind::Server: return "server";
    case HostKind::Test: return "test";
    }
    return "unspecified";
}

std::vector<std::string> capabilityNames(HostCapability capabilities)
{
    std::vector<std::string> names;
    if (testFlag(capabilities, HostCapability::Widgets)) {
        names.emplace_back("widgets");
    }
    if (testFlag(capabilities, HostCapability::Render)) {
        names.emplace_back("render");
    }
    return names;
}

std::string pluginDomainName(PluginDomain domain)
{
    return domain == PluginDomain::Product ? "product" : "shared";
}

std::string pluginScopeName(PluginScope scope)
{
    switch (scope) {
    case PluginScope::BuiltIn: return "builtin";
    case PluginScope::User: return "user";
    case PluginScope::AllUsers: return "all-users";
    }
    return "builtin";
}

std::string availabilityReasonName(CommandAvailabilityReason reason)
{
    switch (reason) {
    case CommandAvailabilityReason::None: return {};
    case CommandAvailabilityReason::NotRegistered: return "not-registered";
    case CommandAvailabilityReason::Disabled: return "disabled";
    case CommandAvailabilityReason::NeedsDocument: return "needs-document";
    case CommandAvailabilityReason::WrongDocumentType: return "wrong-document-type";
    case CommandAvailabilityReason::NeedsView: return "needs-view";
    case CommandAvailabilityReason::MissingHostCapability: return "missing-host-capability";
    case CommandAvailabilityReason::NotInteractive: return "not-interactive";
    case CommandAvailabilityReason::NotApplicable: return "not-applicable";
    case CommandAvailabilityReason::Unavailable: return "unavailable";
    }
    return {};
}

std::vector<std::string> commandFlagNames(CommandFlags flags)
{
    std::vector<std::string> names;
    if (testFlag(flags, CommandFlags::Undoable)) {
        names.emplace_back("undoable");
    }
    if (testFlag(flags, CommandFlags::Exclusive)) {
        names.emplace_back("exclusive");
    }
    if (testFlag(flags, CommandFlags::LongRunning)) {
        names.emplace_back("long-running");
    }
    return names;
}

} // namespace detail

VN_APPFW_NS_END
