# vn_msvc_compile_options — the MSVC options every target built from this repository's own sources needs.
#
# Usage:
#
#     vn_msvc_compile_options(<target>)
#
# The four flags are ONE statement, shared by vn_add_library, vn_add_plugin and the product libraries that are
# deliberately plain add_library() targets (MeshStudioCore). Restating them at each call site was two answers to one
# question (G1): a new flag had to be remembered in three places, and a product library silently missed one until its
# headers failed to parse.
#
# They are PRIVATE and target-scoped on purpose: this helper is never used for FetchContent dependencies, so a global
# add_compile_options() would leak into them (assimp sets its own /source-charset:utf-8, which conflicts with /utf-8).
#
# - /utf-8           Sources are UTF-8; MSVC otherwise reads them in the active code page (936 on this machine).
# - /EHsc            C++ exceptions; without it a throw crossing this boundary is not unwound.
# - /Zc:preprocessor __VA_OPT__ (VN_OBJECT_META and friends); the traditional preprocessor cannot expand it.
# - /Zc:__cplusplus  The real language version instead of the legacy 199711L value.
function(vn_msvc_compile_options target)
    if(NOT MSVC)
        return()
    endif()
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "vn_msvc_compile_options(${target}): '${target}' is not a target")
    endif()
    target_compile_options(${target} PRIVATE /utf-8 /EHsc /Zc:preprocessor /Zc:__cplusplus)
endfunction()
