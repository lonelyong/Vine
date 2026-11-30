# Proves the pre-boot answers leave no trace: `vntest-cli --version` and `--help` must not construct an Application, so
# they must not create the user data directory (or a log/config directory under it). The environment is redirected into
# one throw-away root; any directory the process creates appears below it.
if(NOT DEFINED CLI)
    message(FATAL_ERROR "CLI is not set")
endif()
if(NOT DEFINED ROOT)
    message(FATAL_ERROR "ROOT is not set")
endif()

file(REMOVE_RECURSE "${ROOT}")

foreach(_option IN ITEMS --version --help)
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E env
            "HOME=${ROOT}/home"
            "XDG_DATA_HOME=${ROOT}/data"
            "APPDATA=${ROOT}/appdata"
            "LOCALAPPDATA=${ROOT}/localappdata"
            "${CLI}" ${_option}
        RESULT_VARIABLE _result
        OUTPUT_VARIABLE _out
        ERROR_VARIABLE _err
        TIMEOUT 30)

    if(NOT _result EQUAL 0)
        message(FATAL_ERROR "${_option} exited ${_result}: ${_err}")
    endif()
    if(NOT _out MATCHES "vntest-cli|Vine Test CLI")
        message(FATAL_ERROR "${_option} printed nothing recognisable: ${_out}")
    endif()
    if(_option STREQUAL "--version" AND NOT _out MATCHES "plugin ABI")
        message(FATAL_ERROR "--version does not carry the plugin ABI: ${_out}")
    endif()
endforeach()

if(EXISTS "${ROOT}")
    file(GLOB_RECURSE _entries "${ROOT}/*")
    message(FATAL_ERROR "a pre-boot answer created files: ${_entries}")
endif()
