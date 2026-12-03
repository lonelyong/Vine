add_executable(urdf2vine main.cpp)
set_target_properties(urdf2vine PROPERTIES FOLDER tools)
target_link_libraries(urdf2vine PRIVATE vn::RoboticsIO vn::RoboticsCore vn::Geom vn::IOBase vn::MeshIO tinyxml2)

# Same options the project's own code uses (see VineCompileOptions.cmake).
vn_compile_options(urdf2vine)
