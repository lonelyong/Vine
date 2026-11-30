# Plugin domains: `app_shell` and `gfx_backend_vk` are shared - every product loads one shell and one render backend,
# so they install once into plugins/vine. A content plugin belongs to the product that gives it meaning: demo_plugin and
# test_plugin are the vntest harness' own content, model_viewer is the model-viewer product's, and each installs under
# plugins/vine/<product_id>, where no other product discovers it.
add_subdirectory(app_shell)
add_subdirectory(demo_plugin)
add_subdirectory(model_viewer)
add_subdirectory(test_plugin)
add_subdirectory(gfx_backend_vk)
