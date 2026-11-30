# The shared plugin domain: a plugin here is one artefact every product discovers, and it installs once into
# plugins/vine. That is the whole test for membership - a plugin that is only one product's content lives in that
# product's own tree instead (src/apps/<product_id>/plugins/, where vn_begin_product states its domain), so nothing
# here names a PRODUCT and no product's content appears here.
#
# app_shell: the GUI shell every windowed product loads, and the console product must be able to load too.
# gfx_backend_vk / gfx_backend_d3d12: render backends, one per platform.
add_subdirectory(app_shell)
add_subdirectory(gfx_backend_vk)
