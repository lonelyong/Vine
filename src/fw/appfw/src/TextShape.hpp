#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <QRegularExpression>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

namespace detail
{

/**
 * @brief Counts the user-perceived characters (Unicode grapheme clusters) of a text.
 *
 * @details
 * - A combining sequence and a joined emoji count as ONE character, which is what a declared minimum or maximum length
 *   means; bytes and UTF-16 code units both answer a different question.
 * - One implementation serves the command declaration (`CommandTextConstraint`) and the configuration description
 *   (`ConfigItem`), so the two cannot measure the same text differently (`G1`).
 *
 * @param text Text to measure.
 * @return The number of grapheme clusters; 0 for an empty text.
 */
int graphemeCount(const String& text);

/**
 * @brief Compiles a pattern that must match a WHOLE value, in the dialect a declared text constraint states.
 *
 * @details
 * - The dialect is Qt's ECMAScript one with the expression anchored to the whole value, which is what
 *   `ConfigItem::regularExpression()` has always meant; both compile through this function (`G6`).
 * - An empty pattern compiles to an expression that matches every text, so "no pattern" needs no separate flag.
 *
 * @param pattern Pattern as declared.
 * @return The compiled pattern; `isValid()` is false when the text is not a usable expression, which registration
 *         refuses for a command declaration and a configuration description reports at construction.
 */
QRegularExpression compileWholeStringPattern(const String& pattern);

/**
 * @brief Whether a text matches a whole-value pattern compiled by compileWholeStringPattern().
 *
 * @param pattern Compiled pattern.
 * @param text    Text to test.
 * @return true when the pattern matches the entire text.
 */
bool matchesWholeString(const QRegularExpression& pattern, const String& text);

} // namespace detail

VN_APPFW_NS_END
