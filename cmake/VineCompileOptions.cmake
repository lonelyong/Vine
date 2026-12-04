# vn_compile_options — the options every target built from this repository's own sources needs.
#
# Usage:
#
#     vn_compile_options(<target>)
#
# ONE statement, shared by vn_add_library (both publish scopes), vn_add_plugin and the product front ends. Restating
# the set at each call site was two answers
# to one question (G1): a new flag had to be remembered in every place, and a target that missed it compiled with no
# warning policy at all.
#
# THE SWITCH RULE IS THE POINT (review 42 `F1`). The SDK's closed enums (Topology, ColorFormat, DepthFormat,
# BlendFactor, AddressMode, ...) are mapped in default-less switches, and the compiler is the enforcement point those
# mapping points name (`StateMapping.hpp`'s file note; `graphics-rendering.md` 2.12). A build that does not enable the
# warning leaves every one of them silent, so a new enumerator reaches a default branch or a wrong refusal instead of a
# compile error. `/we4062` and `-Wswitch -Werror=switch` are the same rule on the two toolchains: "an enum switch that
# does not name every enumerator does not compile".
#
# They are PRIVATE and target-scoped on purpose: this helper is never used for FetchContent dependencies, so a global
# add_compile_options() would leak into them (assimp sets its own /source-charset:utf-8, which conflicts with /utf-8).
#
# - /utf-8           Sources are UTF-8; MSVC otherwise reads them in the active code page (936 on this machine).
# - /EHsc            C++ exceptions; without it a throw crossing this boundary is not unwound.
# - /Zc:preprocessor __VA_OPT__ (VN_OBJECT_META and friends); the traditional preprocessor cannot expand it.
# - /Zc:__cplusplus  The real language version instead of the legacy 199711L value.
# - /we4062          C4062 (an enumerator is not handled by a switch) is an ERROR; see the switch rule above.
#
# The equivalent for a whole directory (the test tree adds its targets with plain add_library) is
# vn_directory_compile_options(): one list, two scopes, because CMake offers two.
set(VN_MSVC_COMPILE_OPTIONS /utf-8 /EHsc /Zc:preprocessor /Zc:__cplusplus)
set(VN_MSVC_WARNING_OPTIONS /we4062)
set(VN_GNU_WARNING_OPTIONS -Wswitch -Werror=switch)

# _vn_compile_option_list(<out_var>) - the ONE list, computed by ONE function.
#
# Both scopes call this and differ only in the CMake command they hand it to, so the policy is stated once and a
# directory-scoped build cannot apply a subset of it.
function(_vn_compile_option_list out_var)
    if(MSVC)
        set(${out_var} "${VN_MSVC_COMPILE_OPTIONS};${VN_MSVC_WARNING_OPTIONS}" PARENT_SCOPE)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        set(${out_var} "${VN_GNU_WARNING_OPTIONS}" PARENT_SCOPE)
    else()
        set(${out_var} "" PARENT_SCOPE)
    endif()
endfunction()

function(vn_compile_options target)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "vn_compile_options(${target}): '${target}' is not a target")
    endif()
    _vn_compile_option_list(options)
    if(options)
        target_compile_options(${target} PRIVATE ${options})
    endif()
endfunction()

# The directory-scoped spelling of the same policy, for a tree whose targets are added by plain add_library() calls
# (tests/): the options have to be stated one scope out. It applies the LIST ABOVE, computed by the same function - only
# the CMake command differs, because CMake offers one command per scope. A flag added to the policy reaches both, and
# a directory that missed it is not a place to look for the difference.
function(vn_directory_compile_options)
    _vn_compile_option_list(options)
    if(options)
        add_compile_options(${options})
    endif()
endfunction()
