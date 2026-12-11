#include <vine/appfw/CommandDocumentVocabulary.hpp>

VN_APPFW_NS_BEGIN

String commandParameterKindToken(CommandParameterKind kind)
{
    switch (kind) {
    case CommandParameterKind::String: return String(u8"string");
    case CommandParameterKind::Integer: return String(u8"integer");
    case CommandParameterKind::Double: return String(u8"double");
    case CommandParameterKind::Point3d: return String(u8"point3d");
    case CommandParameterKind::File: return String(u8"file");
    case CommandParameterKind::Directory: return String(u8"directory");
    case CommandParameterKind::Choice: return String(u8"choice");
    }
    return String(u8"string");
}

String commandStatusToken(CommandStatus status)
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

String commandShapeKindToken(const CommandShape& shape)
{
    switch (shape.kind) {
    case CommandShape::Kind::Leaf: return commandParameterKindToken(shape.leaf_kind);
    case CommandShape::Kind::Record: return String(u8"record");
    case CommandShape::Kind::List: return String(u8"list");
    }
    return String(u8"value");
}

VN_APPFW_NS_END
