#pragma once

#include <string>

#include <QByteArray>
#include <QJsonValue>
#include <QString>

#include <vine/String.hpp>

#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/appfw/appfw_global.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief The JSON spelling of the command vocabulary: a value, a parameter kind, a shape and a status.
 *
 * @details
 * - The declaration listing (`list-commands --json`) and a command result (`exec --format json`) read it, and the
 *   version line shares the string conversions, so a consumer parses one spelling instead of learning a second for
 *   the same fact (`G1`, `G6`).
 * - Every function is pure: the DECLARATION decides the output, never the value's own storage, so a Double supplied
 *   as an integer token is still a JSON number and a Point3d is still `{x, y, z}`.
 * - It is an internal header: it needs Qt's JSON types, which are an implementation detail of the host and not part
 *   of the installed SDK.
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
 * @brief Returns the stable machine spelling of a parameter kind.
 *
 * @param kind Kind to spell.
 * @return The token a consumer reads (`string`, `integer`, `double`, `point3d`, `file`, `directory`, `choice`).
 */
std::string parameterKindName(CommandParameterKind kind);

/**
 * @brief Returns the stable machine spelling of a command status.
 *
 * @param status Status to spell.
 * @return The token a consumer reads (`success`, `failed`, `not_applicable`, `cancelled`, `invalid_arguments`).
 */
std::string statusName(CommandStatus status);

/**
 * @brief Returns the stable machine spelling of a declared output shape's outer node.
 *
 * @details
 * - A leaf keeps the kind vocabulary (`integer`, `text`, ...), so a scalar output's document does not change when
 *   shapes arrive; a record and a list are named by their shape.
 *
 * @param shape Shape whose outer node is named.
 * @return The token a consumer reads.
 */
std::string outputKindName(const CommandShape& shape);

/**
 * @brief Renders one produced value in the JSON type of its DECLARED kind.
 *
 * @details
 * - The kind decides the shape, never the value's own storage: a Double is a JSON number even when it was supplied
 *   as an integer token, and a Point3d is an object with x/y/z rather than the record's `x,y,z` text.
 * - A value that does not hold the declared kind is a framework invariant (dispatch converts it); the fallback to
 *   the canonical text keeps a diagnostic readable instead of dropping the field.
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

} // namespace detail

VN_APPFW_NS_END
