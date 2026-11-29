# Products: each application subdirectory is one installed front end (Vine, vine-cli, model-viewer); common holds
# the product identity every front end shares. Libraries live beside this directory in src/<layer>; uninstalled
# developer tools stay in tools/.
add_subdirectory(common)
add_subdirectory(vine)
add_subdirectory(vine-cli)
add_subdirectory(model-viewer)
