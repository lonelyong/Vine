#pragma once

#include <vine/appfw/appfw_global.hpp>

#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

namespace detail
{

/**
 * @brief Reports whether a declared parameter name is reserved by a process-level option.
 *
 * @details
 * - Process options belong to the CLI run and may appear before or after an action; an action parameter with the same
 *   long name would make one spelling mean two things depending on position (`G1`, `G4`), so action tables refuse it.
 *
 * @param name Parameter name without the leading dashes.
 * @return true when a process option owns that long name.
 */
VN_APPFW_API bool isProcessOptionName(const String& name);

} // namespace detail

VN_APPFW_NS_END
