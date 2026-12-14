#include "JsonCommandOutputSerializer.hpp"

#include <algorithm>
#include <utility>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <vine/appfw/CommandDocumentVocabulary.hpp>

#include "CommandJsonValue.hpp"
#include "TextConversion.hpp"

VN_APPFW_NS_BEGIN

VN_OBJECT_META_IMPL(JsonCommandOutputSerializer, ICommandOutputSerializer)

JsonCommandOutputSerializer::JsonCommandOutputSerializer() = default;

JsonCommandOutputSerializer::~JsonCommandOutputSerializer() = default;

String JsonCommandOutputSerializer::name() const
{
    return String(u8"json");
}

String JsonCommandOutputSerializer::description() const
{
    return String(u8"one JSON document: the status, the message and every declared output");
}

String JsonCommandOutputSerializer::serialize(const CommandResult& result, std::span<const CommandOutput> declared) const
{
    QJsonObject root;
    root.insert(QStringLiteral("schema"), static_cast<int>(kCommandDocumentSchema));
    root.insert(QStringLiteral("status"), detail::toQString(commandStatusName(result.status())));
    root.insert(QStringLiteral("message"), detail::toQString(result.message()));

    // The declaration is the contract: walk IT, not the produced list, so the order is canonical and each value is
    // read with the kind the declaration states. Dispatch has already refused a produced value the table does not
    // declare, so the missing case here is a framework invariant, not a caller-visible possibility.
    const auto produced = result.outputs();
    QJsonArray outputs;
    for (const CommandOutput& output : declared) {
        const auto entry =
            std::find_if(produced.begin(), produced.end(), [&output](const std::pair<String, CommandValue>& candidate) {
                return candidate.first == output.name;
            });
        if (entry == produced.end()) {
            continue;
        }
        QJsonObject object;
        object.insert(QStringLiteral("name"), detail::toQString(output.name));
        object.insert(QStringLiteral("kind"), detail::toQString(commandShapeKindName(output.shape)));
        object.insert(QStringLiteral("value"), detail::shapeValueJson(entry->second, output.shape));
        outputs.append(object);
    }
    root.insert(QStringLiteral("outputs"), outputs);
    return detail::fromQByteArray(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

VN_APPFW_NS_END
