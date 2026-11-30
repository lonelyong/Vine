# The model-viewer product: the plugin deploys under plugins/vine/products/model-viewer in the build tree, the executable
# carries the product id as its name, and the shell stays in the shared root. A mismatch between vn_add_plugin(PRODUCT)
# and vn_add_product(ID) leaves the product root unscanned and is silent at run time (appfw-app-hosts.md §9 N12), so
# this pins both sides of the declaration.
if(NOT DEFINED PLUGIN OR NOT DEFINED APP OR NOT DEFINED SHARED)
    message(FATAL_ERROR "ModelViewerProductLayout.cmake: PLUGIN, APP and SHARED must be set")
endif()

get_filename_component(plugin_dir "${PLUGIN}" DIRECTORY)
if(NOT plugin_dir MATCHES "plugins[/\\\\]vine[/\\\\]products[/\\\\]model-viewer$")
    message(FATAL_ERROR "model_viewer is not under the model-viewer product root: ${PLUGIN}")
endif()

get_filename_component(app_name "${APP}" NAME_WE)
if(NOT app_name STREQUAL "model-viewer")
    message(FATAL_ERROR "the product executable is '${app_name}', expected 'model-viewer' (vn_add_product ID)")
endif()

get_filename_component(shared_dir "${SHARED}" DIRECTORY)
if(NOT shared_dir MATCHES "plugins[/\\\\]vine$")
    message(FATAL_ERROR "app_shell is not in the shared root: ${SHARED}")
endif()

message(STATUS "model-viewer product layout: plugin under products/model-viewer, executable named model-viewer, shell shared")
