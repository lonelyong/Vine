# The GameDemo kit: the product's pure gameplay model (level description, floor collision and first-person player
# state). It links no graphics, windowing or appfw module: the content plugin builds the scene and drives the camera,
# and the test suite links the same compiled image without a host (G2).
#
# vn_add_library() reads the publish scope from the directory: this one is inside the product root opened by
# vn_begin_product(gamedemo PACKAGE GameDemo), so the image joins the product's export set and the product root
# finishes the GameDemo package at the end of its directory.
vn_add_library(KIT_TARGET_NAME Kit)

target_link_libraries(${KIT_TARGET_NAME} PUBLIC vn::Math)
