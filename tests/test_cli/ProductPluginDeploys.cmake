# T32: a PRODUCT plugin target deploys under plugins/vine/<id> in the build tree, keeps its shared-root sibling in
# place, and still resolves <build>/lib; a shared target keeps its own root.
#
# The fixture (tests/test_cli/product_plugin) links two libraries no other module in the process loads:
#   * libcli_fixture_dep in <build>/lib, marked VN_HOST_SHIPPED - reached through the product root's RUNPATH depth;
#   * libcli_private_dep, built OUTSIDE every RUNPATH directory - reached only through the copy vn_add_plugin deploys
#     into plugins/vine/<id>/cli_product_fixture/ (appfw-plugin-system.md 2.6 / F10 / T11).
# "loaded" therefore proves both rules in one observation; the metadata carries both markers.
if(NOT DEFINED CLI)
    message(FATAL_ERROR "ProductPluginDeploys.cmake: CLI is not set")
endif()
if(NOT DEFINED PLUGIN_ROOT OR NOT DEFINED LIB_DIR OR NOT DEFINED PRODUCT_ID)
    message(FATAL_ERROR "ProductPluginDeploys.cmake: PLUGIN_ROOT / LIB_DIR / PRODUCT_ID are not set")
endif()

execute_process(COMMAND "${CLI}" --no-config --list-plugins --json
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "${CLI} --list-plugins failed (${result}):\n${errors}")
endif()

string(JSON plugin_count ERROR_VARIABLE json_error LENGTH "${output}" plugins)
if(NOT json_error STREQUAL "NOTFOUND")
    message(FATAL_ERROR "the listing is not one JSON document (${json_error}):\n${output}")
endif()

set(fixture_domain "")
set(fixture_product "")
set(fixture_state "")
set(fixture_description "")
set(shell_domain "")
math(EXPR last_plugin "${plugin_count} - 1")
foreach(index RANGE ${last_plugin})
    string(JSON name GET "${output}" plugins ${index} name)
    if(name STREQUAL "cli_product_fixture")
        string(JSON fixture_domain GET "${output}" plugins ${index} domain)
        string(JSON fixture_product GET "${output}" plugins ${index} product_id)
        string(JSON fixture_state GET "${output}" plugins ${index} state)
        string(JSON fixture_description GET "${output}" plugins ${index} description)
    elseif(name STREQUAL "app_shell")
        string(JSON shell_domain GET "${output}" plugins ${index} domain)
    endif()
endforeach()

if(NOT fixture_domain STREQUAL "product")
    message(FATAL_ERROR
        "cli_product_fixture is not in the product domain (got '${fixture_domain}'); the PRODUCT keyword did not move "
        "the output directory.\n${output}")
endif()
if(NOT fixture_product STREQUAL PRODUCT_ID)
    message(FATAL_ERROR "cli_product_fixture names product '${fixture_product}', expected '${PRODUCT_ID}'.\n${output}")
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

# The private copy: present in <plugin root>/cli_product_fixture/, and nowhere the RUNPATH names.
file(GLOB private_copy "${PLUGIN_ROOT}/cli_product_fixture/*cli_private_dep*")
if(NOT private_copy)
    message(FATAL_ERROR
        "vn_add_plugin did not deploy the private dependency into ${PLUGIN_ROOT}/cli_product_fixture/: the plugin's "
        "own files must live in <root>/<short_name>/ (appfw-plugin-system.md 2.6).")
endif()
file(GLOB private_in_lib "${LIB_DIR}/*cli_private_dep*")
if(private_in_lib)
    message(FATAL_ERROR
        "libcli_private_dep also exists in ${LIB_DIR} (${private_in_lib}); the test would pass without the private "
        "directory, so it would prove nothing.")
endif()
if(NOT fixture_description MATCHES "resolved from the plugin's own directory")
    message(FATAL_ERROR
        "the fixture did not report the private dependency (description: '${fixture_description}'); the plugin's "
        "imports did not resolve through its own directory.\n${output}")
endif()

message(STATUS "T32: product plugin deployed under plugins/vine/${PRODUCT_ID}, loaded with its lib/ and private dependencies")
