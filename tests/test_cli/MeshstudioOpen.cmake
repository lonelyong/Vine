# Writes a one-triangle OBJ, runs `meshstudio-cli open_mesh in.obj`, and fails unless the successful result names the
# document and its type. That is the CLI's user-visible answer to "what did the open create": the command's declared
# outputs (`document`, `type`), rendered by the one result renderer - never a CLI special case (meshstudio.md 2.17/F2,
# appfw-command-arguments.md F15).
file(WRITE "${IN_OBJ}" "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n")

execute_process(
    COMMAND "${CLI}" --no-config exec open_mesh "${IN_OBJ}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli open_mesh failed (${result}): ${error}")
endif()
if(NOT output MATCHES "document: ")
    message(FATAL_ERROR "the open result does not name the document: ${output}")
endif()
if(NOT output MATCHES "type: model")
    message(FATAL_ERROR "the open result does not name the type: ${output}")
endif()
