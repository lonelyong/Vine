#include "CommandJsonText.hpp"

#include <cstddef>
#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandDeclaration.hpp>

VN_APPFW_NS_BEGIN

namespace detail
{

QString toQString(const String& text)
{
    return QString::fromUtf8(text.std_str_view().data(), static_cast<int>(text.size()));
}

String fromQByteArray(const QByteArray& bytes)
{
    return String::fromUtf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())));
}

std::string parameterKindName(CommandParameterKind kind)
{
    switch (kind) {
    case CommandParameterKind::String: return "string";
    case CommandParameterKind::Integer: return "integer";
    case CommandParameterKind::Double: return "double";
    case CommandParameterKind::Point3d: return "point3d";
    case CommandParameterKind::File: return "file";
    case CommandParameterKind::Directory: return "directory";
    case CommandParameterKind::Choice: return "choice";
    }
    return "string";
}

std::string statusName(CommandStatus status)
{
    switch (status) {
    case CommandStatus::Success: return "success";
    case CommandStatus::Failed: return "failed";
    case CommandStatus::NotApplicable: return "not_applicable";
    case CommandStatus::Cancelled: return "cancelled";
    case CommandStatus::InvalidArguments: return "invalid_arguments";
    }
    return "failed";
}

std::string outputKindName(const CommandShape& shape)
{
    switch (shape.kind) {
    case CommandShape::Kind::Leaf: return parameterKindName(shape.leaf_kind);
    case CommandShape::Kind::Record: return "record";
    case CommandShape::Kind::List: return "list";
    }
    return "value";
}

QJsonValue valueJson(const CommandValue& value, CommandParameterKind kind)
{
    switch (kind) {
    case CommandParameterKind::Integer:
        if (const int* number = value.integerValue()) {
            return QJsonValue(*number);
        }
        break;
    case CommandParameterKind::Double:
        if (const double* number = value.doubleValue()) {
            return QJsonValue(*number);
        }
        if (const int* number = value.integerValue()) {
            return QJsonValue(static_cast<double>(*number));
        }
        break;
    case CommandParameterKind::Point3d:
        if (const math::Point3d* point = value.pointValue()) {
            QJsonObject object;
            object.insert(QStringLiteral("x"), point->x);
            object.insert(QStringLiteral("y"), point->y);
            object.insert(QStringLiteral("z"), point->z);
            return object;
        }
        break;
    case CommandParameterKind::String:
    case CommandParameterKind::File:
    case CommandParameterKind::Directory:
    case CommandParameterKind::Choice:
        if (const String* text = value.stringValue()) {
            return toQString(*text);
        }
        break;
    }
    return toQString(value.toString());
}

QJsonValue shapeValueJson(const CommandValue& value, const CommandShape& shape)
{
    if (shape.kind == CommandShape::Kind::Leaf) {
        return valueJson(value, shape.leaf_kind);
    }

    const std::vector<CommandValue>* items = value.listValue();
    if (items == nullptr) {
        return toQString(value.toString());
    }

    if (shape.kind == CommandShape::Kind::List) {
        QJsonArray array;
        for (const CommandValue& item : *items) {
            array.append(shapeValueJson(item, shape.children.front()));
        }
        return array;
    }

    if (items->size() != shape.children.size()) {
        return toQString(value.toString());
    }
    QJsonObject object;
    for (std::size_t index = 0; index < shape.children.size(); ++index) {
        const CommandShape& field = shape.children[index];
        object.insert(toQString(field.name), shapeValueJson((*items)[index], field));
    }
    return object;
}

} // namespace detail

VN_APPFW_NS_END
