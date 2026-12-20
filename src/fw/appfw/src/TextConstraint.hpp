#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <QRegularExpression>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

// The RULES of a declared text constraint, applied to one value: how many user-perceived characters it has, and
// whether it matches the declared whole-value pattern. One implementation for every reader that asks either question,
// so `ConfigItem.cpp` and the command checker cannot measure or match the same text differently.
//
// The name is the domain's own word: `CommandTextConstraint` and `ConfigItem`'s text description both declare a text
// constraint, and this header is its mechanism. `Shape` was not available: it already names a declared output's
// structure in this module (`CommandShape`, `commandShapeKindName`, `shapeDeclarationJson`), so `TextShape` read as a
// second meaning of the word.
//
// This is MECHANISM, not SDK surface (`ConfigItem.cpp`, `CommandGrammar.cpp` and the command parameter form are its only
// readers), so the declarations carry no export macro: only the module itself links them. A test that needs one adds
// this header to its include root - and the declaration then needs VN_APPFW_API, because an in-tree test is an
// executable linking the module's shared library (`check_export_annotations.py`).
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
int graphemeClusterCount(const String& text);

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
QRegularExpression compileWholeTextPattern(const String& pattern);

/**
 * @brief Whether a text matches a pattern compiled by compileWholeTextPattern().
 *
 * @details
 * - This applies the supplied pattern; it does not add whole-value anchors. Use compileWholeTextPattern() for the
 *   declared text-constraint dialect, which matches the entire value.
 *
 * @param pattern Compiled pattern.
 * @param text    Text to test.
 * @return true when the pattern matches the text.
 */
bool matchesTextPattern(const QRegularExpression& pattern, const String& text);

} // namespace detail

VN_APPFW_NS_END
