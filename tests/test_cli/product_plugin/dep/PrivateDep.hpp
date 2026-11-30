#pragma once

#if defined(_WIN32)
#    if defined(CLI_PRIVATE_DEP_BUILD)
#        define CLI_PRIVATE_DEP_API __declspec(dllexport)
#    else
#        define CLI_PRIVATE_DEP_API __declspec(dllimport)
#    endif
#elif defined(__GNUC__)
#    define CLI_PRIVATE_DEP_API __attribute__((visibility("default")))
#else
#    define CLI_PRIVATE_DEP_API
#endif

namespace vn::cli_fixture {

/**
 * @brief Answers with the marker the plugin's metadata carries when this library was resolved.
 *
 * @return A static string naming the directory the plugin reached it through.
 */
CLI_PRIVATE_DEP_API const char* privateGreeting();

} // namespace vn::cli_fixture
