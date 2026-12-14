#pragma once

#include "appfw_global.hpp"

#include <variant>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief One scalar configuration value: the four types a key stores, as a closed set.
 *
 * @details
 * - The type is the VALUE's, so a value that travels between the layers that name it - a choice option, an item's
 *   default, `ConfigManager::setValue()` - carries what it holds instead of leaving each reader to cast it back
 *   (`G1`, `G4`). `std::any` served that role while the set was only stated in a comment.
 * - `bool`, `int`, `double` and `String` are the scalar family `ConfigManager` stores; its arrays are a separate
 *   family with their own setters and getters, and are deliberately not alternatives here (a `ConfigValue` never
 *   names a list).
 * - `ConfigItemType` is the DESCRIPTOR's vocabulary (which editor the item picks); the mapping between the two is
 *   `ConfigItem::defaultType()`, so a default's alternative and the type an editor reads cannot disagree.
 * - A choice option is one of these values. A choice whose values are bools is coherent (a two-state list built
 *   by hand); the `choices()` builder's overloads take int, double and String, which is why a generated choice has
 *   one of those three.
 */
using ConfigValue = std::variant<bool, int, double, String>;

VN_APPFW_NS_END
