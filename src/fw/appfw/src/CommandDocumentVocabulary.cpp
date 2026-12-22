#include <vine/appfw/CommandDocumentVocabulary.hpp>

VN_APPFW_NS_BEGIN

String commandParameterKindName(CommandParameterKind kind)
{
    switch (kind) {
    case CommandParameterKind::String: return String(u8"string");
    case CommandParameterKind::Integer: return String(u8"integer");
    case CommandParameterKind::Double: return String(u8"double");
    case CommandParameterKind::Point3d: return String(u8"point3d");
    case CommandParameterKind::File: return String(u8"file");
    case CommandParameterKind::Directory: return String(u8"directory");
    case CommandParameterKind::Choice: return String(u8"choice");
    case CommandParameterKind::Source: return String(u8"source");
    }
    return String(u8"string");
}

String commandStatusName(CommandStatus status)
{
    switch (status) {
    case CommandStatus::Success: return String(u8"success");
    case CommandStatus::Failed: return String(u8"failed");
    case CommandStatus::NotApplicable: return String(u8"not_applicable");
    case CommandStatus::Cancelled: return String(u8"cancelled");
    case CommandStatus::InvalidArguments: return String(u8"invalid_arguments");
    }
    return String(u8"failed");
}

String commandShapeKindName(const CommandShape& shape)
{
    switch (shape.kind) {
    case CommandShape::Kind::Leaf: return commandParameterKindName(shape.leaf_kind);
    case CommandShape::Kind::Record: return String(u8"record");
    case CommandShape::Kind::List: return String(u8"list");
    }
    return String(u8"value");
}

String commandAvailabilityReasonName(CommandAvailabilityReason reason)
{
    switch (reason) {
    case CommandAvailabilityReason::None: return {};
    case CommandAvailabilityReason::NotRegistered: return String(u8"not-registered");
    case CommandAvailabilityReason::Disabled: return String(u8"disabled");
    case CommandAvailabilityReason::NeedsDocument: return String(u8"needs-document");
    case CommandAvailabilityReason::WrongDocumentType: return String(u8"wrong-document-type");
    case CommandAvailabilityReason::NeedsView: return String(u8"needs-view");
    case CommandAvailabilityReason::MissingHostCapability: return String(u8"missing-host-capability");
    case CommandAvailabilityReason::NotInteractive: return String(u8"not-interactive");
    case CommandAvailabilityReason::NotApplicable: return String(u8"not-applicable");
    case CommandAvailabilityReason::Unavailable: return String(u8"unavailable");
    }
    return {};
}

std::vector<String> commandFlagNames(CommandFlags flags)
{
    std::vector<String> names;
    if (testFlag(flags, CommandFlags::Undoable)) {
        names.push_back(String(u8"undoable"));
    }
    if (testFlag(flags, CommandFlags::Exclusive)) {
        names.push_back(String(u8"exclusive"));
    }
    if (testFlag(flags, CommandFlags::LongRunning)) {
        names.push_back(String(u8"long-running"));
    }
    if (testFlag(flags, CommandFlags::TopLevelOnly)) {
        names.push_back(String(u8"top-level-only"));
    }
    return names;
}

String hostKindName(HostKind kind)
{
    switch (kind) {
    case HostKind::Unspecified: return String(u8"unspecified");
    case HostKind::Desktop: return String(u8"desktop");
    case HostKind::Console: return String(u8"console");
    case HostKind::Server: return String(u8"server");
    case HostKind::Test: return String(u8"test");
    }
    return String(u8"unspecified");
}

std::vector<String> hostCapabilityNames(HostCapability capabilities)
{
    std::vector<String> names;
    if (testFlag(capabilities, HostCapability::Widgets)) {
        names.push_back(String(u8"widgets"));
    }
    if (testFlag(capabilities, HostCapability::Render)) {
        names.push_back(String(u8"render"));
    }
    return names;
}

VN_APPFW_NS_END
