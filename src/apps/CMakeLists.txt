# Products: each application subdirectory is one installed front end (vntest, vntest-cli, model-viewer); common holds
# the product identity every front end shares. Libraries live beside this directory in src/<layer>; uninstalled
# developer tools stay in tools/.
add_subdirectory(common)
add_subdirectory(vntest)
add_subdirectory(vntest-cli)
add_subdirectory(model-viewer)
