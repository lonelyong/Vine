cmake_minimum_required(VERSION 3.20)

project(
    Vine
    VERSION "1.0.0"
    DESCRIPTION "Vine 3d modeling"
    HOMEPAGE_URL "https://github.com/zuijiuzhou/Vine"
    LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

# Third-party dependencies are downloaded via FetchContent by default. Turn
# this OFF to consume them from vcpkg or a local/system install instead; a
# toolchain or prefix path must then make find_package() locate them.
option(VN_USE_FETCHCONTENT "Automatically download third-party dependencies via FetchContent" ON)

# CMAKE_INSTALL_BINDIR: Executable programs
include(GNUInstallDirs)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# 素材目录自带搬运规则：构建期拷到 bin 旁边、安装到 prefix 根（见 test_data/CMakeLists.txt）。
add_subdirectory(test_data)

set(CMAKE_DEBUG_POSTFIX d)
set(CMAKE_RELEASE_POSTFIX "")
set(CMAKE_RELWITHDEBINFO_POSTFIX "")
set(CMAKE_MINSIZEREL_POSTFIX "")
set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# UNIX, WIN32, LINUX, APPLE, ANDROID, IOS, MACOS, etc. 目标平台类型(不是构建平台类型)，与编译器无关
# MSVC, GNU, Clang, AppleClang, etc. 编译器类型，与目标平台无关
# CMAKE_HOST_SYSTEM_NAME, CMAKE_HOST_SYSTEM_VERSION, CMAKE_HOST_SYSTEM_PROCESSOR 主机系统信息(编译器所在的系统)
# CMAKE_SYSTEM_NAME, CMAKE_SYSTEM_VERSION, CMAKE_SYSTEM_PROCESSOR 目标系统信息(编译器要生成的程序运行的系统)

if(UNIX AND NOT ANDROID)
    # 设置RUNPATH的值，优先级低于LD_LIBRARY_PATH
    # set(CMAKE_BUILD_RPATH "$ORIGIN")
    set(CMAKE_INSTALL_RPATH
        $ORIGIN
        $ORIGIN/../lib)
    # RUNPATH使用相对于ORIGIN的路径
    set(CMAKE_BUILD_RPATH_USE_ORIGIN ON)
    # BUILD附加CMAKE_INSTALL_RPATH
    set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)
    # 安装时添加link_directories target_link_directories的路径到RUNPATH
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH OFF)
endif()

if(WIN32)
    add_definitions(-DUNICODE -D_UNICODE)
endif()

if(MSVC)
    # MSVC compile options are applied per-target to the project's own code
    # (see vn_add_library / vn_add_plugin / src/apps / tests / third_party), NOT
    # globally: a global add_compile_options() would leak into FetchContent
    # dependencies (e.g. assimp sets its own /source-charset:utf-8, which
    # conflicts with /utf-8 -> D8016).
    # Generate the linker program database (PDB) so DLLs/exes are debuggable in
    # Debug/RelWithDebInfo builds (applies to appfw, plugins, tests, ...).
    add_link_options($<$<CONFIG:Debug,RelWithDebInfo>:/DEBUG>)
    add_compile_options(/MP)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(-finput-charset=UTF-8 -fexec-charset=UTF-8)
endif()

list(INSERT CMAKE_MODULE_PATH 0 ${CMAKE_SOURCE_DIR}/cmake)


# link_directories(${CMAKE_LIBRARY_OUTPUT_DIRECTORY})

set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# vn_begin_product() / vn_add_product(): the one statement of a product root's id and of an installed front end's
# subsystem, name, solution folder and install rule (see cmake/VineProductHelper.cmake). Function definitions only, so
# the top level is the right place for them.
include(VineProductHelper)

# Shader embedding rules are declared here, at the top level, so that targets in
# any directory below (src/... and tests/...) can depend on the same generated
# header (see cmake/VineShaders.cmake).
include(VineShaders)

# vn_add_translations(): a module's own .ts files, compiled with lrelease and embedded into that module's binary
# (see cmake/VineTranslate.cmake). Function definitions only, so the top level is the right place for it.
include(VineTranslate)

# vn_provide_glslang(): the ONE glslang provisioning decision, for every target that compiles GLSL at run time
# (see cmake/VineGlslang.cmake). Called at the TOP LEVEL on purpose: an IMPORTED target is directory-scoped, so one
# created inside third_party/ would be invisible to the plugins under src/.
include(VineGlslang)
vn_provide_glslang()

# vn_compile_options() / vn_directory_compile_options(): the ONE statement of the options every target built from this
# repository's own sources needs, including the enum-switch warning the SDK's closed-set mappings are enforced by
# (see cmake/VineCompileOptions.cmake, review 42 F1). Included at the top level because a variable is directory-scoped:
# src/, tools/ and tests/ must see the same lists, and a second copy per directory is the drift this helper removes.
include(VineCompileOptions)

add_subdirectory(third_party)
add_subdirectory(src)
add_subdirectory(tools/urdf2vine)

# Cross-platform: runs windeployqt on Windows and only copies the offscreen
# platform plugin elsewhere (see cmake/VineDeployQt.cmake).
include(VineDeployQt)

enable_testing()
add_subdirectory(tests)

include(CMakePackageConfigHelpers)

message(${CMAKE_CURRENT_BINARY_DIR})
message(${CMAKE_BINARY_DIR})

# configure VineConfig.cmake
configure_package_config_file(${CMAKE_SOURCE_DIR}/cmake/VineConfig.cmake.in
    "${CMAKE_BINARY_DIR}/VineConfig.cmake" # The output file
    INSTALL_DESTINATION lib/cmake/vine # The install location for the generated config file, relative to CMAKE_INSTALL_PREFIX
)
install(
    FILES
    "${CMAKE_BINARY_DIR}/VineConfig.cmake"
    #"${CMAKE_BINARY_DIR}/VineConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/vine
)
install(EXPORT VineTargets
    NAMESPACE vn::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/vine
)
