 
vn_add_library(ROBOTICS_CORE_TARGET_NAME RoboticsCore)

target_link_libraries(${ROBOTICS_CORE_TARGET_NAME}
    PUBLIC vn::Core vn::Math vn::Geom vn::Models vn::Global)
