#include "TerminalColumns.hpp"

#include <cstdlib>

#if defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>

#    include <io.h>
#else
#    include <sys/ioctl.h>
#    include <unistd.h>
#endif

#include "TextTable.hpp"

VN_APPFW_NS_BEGIN

namespace detail
{

namespace
{

#if defined(_WIN32)

/**
 * @brief Returns the display columns a terminal handle reports, or 0 when it is not a console.
 */
std::size_t columnsOf(DWORD handle)
{
    const HANDLE console = GetStdHandle(handle);
    if (console == nullptr || console == INVALID_HANDLE_VALUE) {
        return 0;
    }
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(console, &info) == 0) {
        return 0;
    }
    // The WINDOW's width, not the buffer's: a console buffer may be far wider than what a person sees.
    const int width = info.srWindow.Right - info.srWindow.Left + 1;
    return width > 0 ? static_cast<std::size_t>(width) : 0;
}

#else

/**
 * @brief Returns the display columns a terminal descriptor reports, or 0 when it is not a terminal.
 */
std::size_t columnsOf(int descriptor)
{
    winsize size;
    if (ioctl(descriptor, TIOCGWINSZ, &size) != 0 || size.ws_col == 0) {
        return 0;
    }
    return static_cast<std::size_t>(size.ws_col);
}

#endif

/**
 * @brief Reads the `COLUMNS` fallback (a shell exports it only sometimes; the terminal is asked first).
 */
std::size_t columnsFromEnvironment()
{
    const char* text = std::getenv("COLUMNS");
    if (text == nullptr || *text == '\0') {
        return 0;
    }
    char*               end   = nullptr;
    const unsigned long value = std::strtoul(text, &end, 10);
    if (end == text || *end != '\0' || value == 0) {
        return 0;
    }
    return static_cast<std::size_t>(value);
}

} // namespace

std::size_t terminalColumns()
{
#if defined(_WIN32)
    if (const std::size_t width = columnsOf(STD_OUTPUT_HANDLE)) {
        return width;
    }
    if (const std::size_t width = columnsOf(STD_ERROR_HANDLE)) {
        return width;
    }
#else
    if (const std::size_t width = columnsOf(STDOUT_FILENO)) {
        return width;
    }
    if (const std::size_t width = columnsOf(STDERR_FILENO)) {
        return width;
    }
#endif
    if (const std::size_t width = columnsFromEnvironment()) {
        return width;
    }
    return kDefaultTextColumns;
}

} // namespace detail

VN_APPFW_NS_END
