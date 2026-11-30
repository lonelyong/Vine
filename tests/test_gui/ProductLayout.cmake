# One product's build-tree layout, pinned where it is built: a PRODUCT plugin deploys under plugins/vine/<id>, the
# product's executable carries the name the build declared, and a shared plugin stays in the shared root. A mismatch
# between vn_add_plugin(PRODUCT) and vn_add_product(ID) leaves the product root unscanned and is silent at run time
# (appfw-app-hosts.md §9 N12), so this pins both sides of every declaration.
#
# -DPLUGIN=<file>    a plugin declared with vn_add_plugin(... PRODUCT <id>)
# -DPRODUCT=<id>     the product id that plugin was declared for
# -DAPP=<file>       the product's executable
# -DAPP_NAME=<name>  the executable name vn_add_product(... ID <id> [NAME <name>]) must produce
# -DSHARED=<file>    a plugin declared without PRODUCT
if(NOT DEFINED PLUGIN OR NOT DEFINED PRODUCT OR NOT DEFINED APP OR NOT DEFINED APP_NAME OR NOT DEFINED SHARED)
    message(FATAL_ERROR "ProductLayout.cmake: PLUGIN, PRODUCT, APP, APP_NAME and SHARED must be set")
endif()

get_filename_component(plugin_dir "${PLUGIN}" DIRECTORY)
if(NOT plugin_dir MATCHES "plugins[/\\\\]vine[/\\\\]${PRODUCT}$")
    message(FATAL_ERROR "the product plugin is not under plugins/vine/${PRODUCT}: ${PLUGIN}")
endif()

get_filename_component(app_name "${APP}" NAME_WE)
if(NOT app_name STREQUAL "${APP_NAME}")
    message(FATAL_ERROR "the product executable is '${app_name}', expected '${APP_NAME}' (vn_add_product ID/NAME)")
endif()

get_filename_component(shared_dir "${SHARED}" DIRECTORY)
if(NOT shared_dir MATCHES "plugins[/\\\\]vine$")
    message(FATAL_ERROR "the shared plugin is not in the shared root: ${SHARED}")
endif()

message(STATUS "product layout ${PRODUCT}: plugin under plugins/vine/${PRODUCT}, executable named ${APP_NAME}, shared root intact")
