// T32 fixture, first half: a library the product-domain plugin links and that no other module in the test process
// loads. It exists only to make the RUNPATH check meaningful: the plugin is dlopen()ed by `vntest-cli`, and the loader
// must find this file in <build>/lib - which a product root reaches only through the extra `../` its RUNPATH gains.
#pragma once

#if defined(_WIN32)
#    if defined(CLI_FIXTURE_DEP_BUILD)
#        define CLI_FIXTURE_DEP_API __declspec(dllexport)
#    else
#        define CLI_FIXTURE_DEP_API __declspec(dllimport)
#    endif
#else
#    define CLI_FIXTURE_DEP_API
#endif

namespace vn::cli_fixture {

/**
 * @brief Returns a greeting that names where it was resolved from.
 *
 * @details
 * - The fixture plugin embeds this text in its metadata description, so the symbol is a real NEEDED reference instead
 *   of a link-only formality; a plugin that loads has therefore resolved this library at run time.
 *
 * @return A static UTF-8 string.
 */
CLI_FIXTURE_DEP_API const char* dependencyGreeting();

} // namespace vn::cli_fixture
