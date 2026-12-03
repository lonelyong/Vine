# vn_compile_options — the options every target built from this repository's own sources needs.
#
# Usage:
#
#     vn_compile_options(<target>)
#
# ONE statement, shared by vn_add_library, vn_add_plugin, the product front ends and the plain add_library() targets
# that are deliberately not built through a helper (MeshStudioCore). Restating the set at each call site was two answers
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

function(vn_compile_options target)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "vn_compile_options(${target}): '${target}' is not a target")
    endif()
    if(MSVC)
        target_compile_options(${target} PRIVATE ${VN_MSVC_COMPILE_OPTIONS} ${VN_MSVC_WARNING_OPTIONS})
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target} PRIVATE ${VN_GNU_WARNING_OPTIONS})
    endif()
endfunction()

# The directory-scoped spelling of the same policy, for a tree whose targets are added by plain add_library() calls
# (tests/). It compiles the SAME lists, so a warning added to the target helper without the directory helper (or the
# other way round) is impossible.
function(vn_directory_compile_options)
    if(MSVC)
        add_compile_options(${VN_MSVC_WARNING_OPTIONS})
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        add_compile_options(${VN_GNU_WARNING_OPTIONS})
    endif()
endfunction()
