# T32: a PRODUCT plugin target deploys under plugins/vine/apps/<id> in the build tree, keeps its shared-root sibling in
# place, and still resolves <build>/lib; a shared target keeps its own root.
#
# The fixture (tests/test_cli/product_plugin) links libcli_fixture_dep, which no other module in the process loads. It
# can appear as "loaded" only if the loader resolved that library through the RUNPATH the product root gains, so this
# script checks the directory rule and the RUNPATH depth in one observation.
if(NOT DEFINED CLI)
    message(FATAL_ERROR "ProductPluginDeploys.cmake: CLI is not set")
endif()

execute_process(COMMAND "${CLI}" --no-config --list-plugins --json
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "vine-cli --list-plugins failed (${result}):\n${errors}")
endif()

string(JSON plugin_count ERROR_VARIABLE json_error LENGTH "${output}" plugins)
if(NOT json_error STREQUAL "NOTFOUND")
    message(FATAL_ERROR "the listing is not one JSON document (${json_error}):\n${output}")
endif()

set(fixture_domain "")
set(fixture_product "")
set(fixture_state "")
set(shell_domain "")
math(EXPR last_plugin "${plugin_count} - 1")
foreach(index RANGE ${last_plugin})
    string(JSON name GET "${output}" plugins ${index} name)
    if(name STREQUAL "cli_product_fixture")
        string(JSON fixture_domain GET "${output}" plugins ${index} domain)
        string(JSON fixture_product GET "${output}" plugins ${index} product_id)
        string(JSON fixture_state GET "${output}" plugins ${index} state)
    elseif(name STREQUAL "app_shell")
        string(JSON shell_domain GET "${output}" plugins ${index} domain)
    endif()
endforeach()

if(NOT fixture_domain STREQUAL "product")
    message(FATAL_ERROR
        "cli_product_fixture is not in the product domain (got '${fixture_domain}'); the PRODUCT keyword did not move "
        "the output directory.\n${output}")
endif()
if(NOT fixture_product STREQUAL "vine-cli")
    message(FATAL_ERROR "cli_product_fixture names product '${fixture_product}', expected 'vine-cli'.\n${output}")
endif()
# "loaded" means dlopen() succeeded; the fixture's dependency lives in <build>/lib and nothing else loaded it, so this
# also proves the product root RUNPATH reached lib/.
if(NOT fixture_state STREQUAL "loaded")
    message(FATAL_ERROR
        "cli_product_fixture is '${fixture_state}', expected 'loaded': the plugin could not resolve its lib/ "
        "dependency from the product root.\n${output}")
endif()
if(NOT shell_domain STREQUAL "shared")
    message(FATAL_ERROR "app_shell is not in the shared domain (got '${shell_domain}').\n${output}")
endif()

message(STATUS "T32: product plugin deployed under apps/vine-cli, loaded with its lib/ dependency")
