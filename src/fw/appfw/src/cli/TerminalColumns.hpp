#pragma once

#include <cstddef>

#include <vine/appfw/appfw_global.hpp>

VN_APPFW_NS_BEGIN

namespace detail
{

/**
 * @brief Returns the display columns of the console this process writes to.
 *
 * @details
 * - Asked of stdout, then stderr (`tool | less` has stdout on a pipe, but a person still reads the terminal), then the
 *   `COLUMNS` fallback; when none answers, the documented default width keeps a pipe's or a CI log's output
 *   deterministic.
 *
 * @return The terminal width in display columns, or the documented default.
 */
VN_APPFW_API std::size_t terminalColumns();

} // namespace detail

VN_APPFW_NS_END
