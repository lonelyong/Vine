#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/appfw_global.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief The Qt rendering of one command value or one declared shape.
 *
 * @details
 * - This is the MECHANISM, not the vocabulary. The tokens a consumer reads (`record`, `point3d`, `not_applicable`)
 *   come from the SDK header `CommandDocumentVocabulary.hpp`; here a value or a shape becomes a `QJsonValue` /
 *   `QJsonObject`, and Qt is a host detail that stays out of the SDK.
 * - Two documents read it - the declaration listing (`list-commands --json`) and a result (`exec --format json`) - so
 *   a shape is rendered one way whichever side of the contract asks: `shapeDeclarationJson()` renders what a command
 *   DECLARED, `shapeValueJson()` renders what the run PRODUCED.
 * - Every function is pure: the DECLARATION decides the output, never the value's own storage, so a Double supplied
 *   as an integer token is still a JSON number and a Point3d is still `{x, y, z}`.
 * - It is an internal header: Qt's JSON types are an implementation detail of the host, not of the SDK, and no test
 *   includes it.
 */
namespace detail
{

/**
 * @brief Converts an SDK string to a QString.
 *
 * @param text UTF-8 text to convert.
 * @return The same text as a QString.
 */
QString toQString(const String& text);

/**
 * @brief Wraps a UTF-8 byte array from Qt back into an SDK string.
 *
 * @param bytes Encoded document produced by QJsonDocument.
 * @return The same bytes as an SDK string.
 */
String fromQByteArray(const QByteArray& bytes);

/**
 * @brief Renders one produced value in the JSON type of its DECLARED kind.
 *
 * @details
 * - The kind decides the shape, never the value's own storage: a Double is a JSON number even when it was supplied
 *   as an integer token, and a Point3d is an object with x/y/z rather than the record's `x,y,z` text.
 * - A value that does not hold the declared kind is a framework invariant (dispatch converts it); the fallback to the
 *   canonical text keeps a diagnostic readable instead of dropping the field.
 *
 * @param value Value to render.
 * @param kind  Declared kind of the value.
 * @return The JSON value.
 */
QJsonValue valueJson(const CommandValue& value, CommandParameterKind kind);

/**
 * @brief Renders one produced value as the JSON shape its DECLARED shape states.
 *
 * @details
 * - A leaf is valueJson() of its kind; a record is an object keyed by the declared field names; a list is an array of
 *   its element's renderings. The declaration decides, so a sequence value needs no tag of its own (`G4`).
 * - A value that does not fit the shape is a framework invariant (the result funnel refused it); the fallback to the
 *   canonical text keeps a diagnostic readable instead of dropping the field, and a record of another arity is one
 *   such case rather than an out-of-bounds read.
 *
 * @param value Value to render.
 * @param shape Declared shape of the value.
 * @return The JSON value.
 */
QJsonValue shapeValueJson(const CommandValue& value, const CommandShape& shape);

/**
 * @brief Renders one DECLARED shape as its document row, with no name of its own.
 *
 * @details
 * - A record states its field table and a list its element, so a consumer reads a declaration without a run; the
 *   outer kind is `commandShapeKindToken()` from the SDK vocabulary.
 * - The name belongs to the owner of the shape (an output's name, a record field's name), so the caller inserts it;
 *   this function never invents one.
 *
 * @param shape Shape to render.
 * @return The shape as one JSON object.
 */
QJsonObject shapeDeclarationJson(const CommandShape& shape);

} // namespace detail

VN_APPFW_NS_END
