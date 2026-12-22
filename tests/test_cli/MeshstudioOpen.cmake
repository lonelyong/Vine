# Writes a one-triangle OBJ, runs `meshstudio-cli open_document_source --type model --input file:in.obj`, and fails
# unless the successful result names the document and its type. That is the CLI's user-visible answer to "what did the
# open create": the shell command's declared outputs (`document`, `type`), rendered by the one result renderer - never a
# CLI special case (meshstudio.md 2.17/F2, appfw-command-arguments.md F15, appfw-document-model.md 2.12).
file(WRITE "${IN_OBJ}" "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n")

execute_process(
    COMMAND "${CLI}" --no-config exec open_document_source --type model --input "file:${IN_OBJ}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli open_document_source failed (${result}): ${error}")
endif()
if(NOT output MATCHES "document: ")
    message(FATAL_ERROR "the open result does not name the document: ${output}")
endif()
if(NOT output MATCHES "type: model")
    message(FATAL_ERROR "the open result does not name the type: ${output}")
endif()

# A raw path is not a source (the Source converter refuses it), and a path with a colon parses as scheme "C" that the
# command refuses: neither may open anything.
execute_process(
    COMMAND "${CLI}" --no-config exec open_document_source --type model "${IN_OBJ}"
    RESULT_VARIABLE raw_result
    OUTPUT_VARIABLE raw_output
    ERROR_VARIABLE raw_error)
if(raw_result EQUAL 0)
    message(FATAL_ERROR "a raw path must not be accepted as a source: ${raw_output}")
endif()
execute_process(
    COMMAND "${CLI}" --no-config exec open_document_source --type model --input ":/dir/a.obj"
    RESULT_VARIABLE other_result
    OUTPUT_VARIABLE other_output
    ERROR_VARIABLE other_error)
if(other_result EQUAL 0)
    message(FATAL_ERROR "a source without a scheme must not be opened: ${other_output}")
endif()
execute_process(
    COMMAND "${CLI}" --no-config exec open_document_source --type model --input "C:/dir/a.obj"
    RESULT_VARIABLE scheme_result
    OUTPUT_VARIABLE scheme_output
    ERROR_VARIABLE scheme_error)
if(scheme_result EQUAL 0)
    message(FATAL_ERROR "a non-file scheme must not be opened: ${scheme_output}")
endif()
