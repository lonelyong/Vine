#include "CommandJsonValue.hpp"

#include <cstddef>
#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/CommandDocumentVocabulary.hpp>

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

QJsonObject shapeDeclarationJson(const CommandShape& shape)
{
    QJsonObject object;
    object.insert(QStringLiteral("kind"), toQString(commandShapeKindToken(shape)));
    if (shape.kind == CommandShape::Kind::Record) {
        QJsonArray fields;
        for (const CommandShape& field : shape.children) {
            QJsonObject row = shapeDeclarationJson(field);
            row.insert(QStringLiteral("name"), toQString(field.name));
            fields.append(row);
        }
        object.insert(QStringLiteral("fields"), fields);
    }
    else if (shape.kind == CommandShape::Kind::List) {
        object.insert(QStringLiteral("element"), shapeDeclarationJson(shape.children.front()));
    }
    return object;
}

} // namespace detail

VN_APPFW_NS_END
