# Drives `brepstudio-cli convert` end to end: a STEP box fixture becomes a text STL (format from the output
# extension), then an OBJ via an explicit `--format` even though the output extension names nothing. It also asserts
# the machine contract: a text encoding on a format without one, and a path naming no format, are caller errors (exit 2)
# that write nothing.
execute_process(
    COMMAND "${FIXTURE}" "${IN_STEP}"
    RESULT_VARIABLE fixture_result
    OUTPUT_VARIABLE fixture_output
    ERROR_VARIABLE fixture_error)
if(NOT fixture_result EQUAL 0)
    message(FATAL_ERROR "BrepStepFixture failed (${fixture_result}): ${fixture_output}${fixture_error}")
endif()

execute_process(
    COMMAND "${CLI}" --no-config exec convert "${IN_STEP}" "${OUT_STL}" --encoding text
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "brepstudio-cli convert failed (${result}): ${output}${error}")
endif()
if(NOT EXISTS "${OUT_STL}")
    message(FATAL_ERROR "brepstudio-cli convert wrote no output file")
endif()
file(READ "${OUT_STL}" head LIMIT 5)
if(NOT head MATCHES "solid")
    message(FATAL_ERROR "the output is not an ASCII STL (starts with '${head}')")
endif()
if(NOT output MATCHES "format: stl")
    message(FATAL_ERROR "the convert result did not name the resolved format: ${output}")
endif()

# The machine contract: under --json stdout is exactly one document carrying the declared outputs in their declared
# kinds, and the resolved format is named even when the extension chose it.
set(JSON_STL "${OUT_STL}.json.stl")
execute_process(
    COMMAND "${CLI}" --no-config exec --format json convert "${IN_STEP}" "${JSON_STL}" --encoding text
    RESULT_VARIABLE json_result
    OUTPUT_VARIABLE json_output
    ERROR_VARIABLE json_error)
if(NOT json_result EQUAL 0)
    message(FATAL_ERROR "brepstudio-cli --json convert failed (${json_result}): ${json_output}${json_error}")
endif()
string(STRIP "${json_output}" json_document)
if(NOT json_document MATCHES "^\\{" OR NOT json_document MATCHES "\\}$")
    message(FATAL_ERROR "stdout is not one JSON document: ${json_document}")
endif()
foreach(fragment "\"status\":\"success\"" "\"schema\":1" "\"name\":\"output\"" "\"kind\":\"file\""
                 "\"name\":\"format\"" "\"value\":\"stl\"")
    if(NOT json_output MATCHES "${fragment}")
        message(FATAL_ERROR "the result document is missing ${fragment}: ${json_output}")
    endif()
endforeach()

# An explicit --format overrides the output extension: the path names nothing, the command writes the named OBJ.
execute_process(
    COMMAND "${CLI}" --no-config exec convert "${IN_STEP}" "${OUT_OBJ}" --format obj
    RESULT_VARIABLE obj_result
    OUTPUT_VARIABLE obj_output
    ERROR_VARIABLE obj_error)
if(NOT obj_result EQUAL 0)
    message(FATAL_ERROR "brepstudio-cli convert --format obj failed (${obj_result}): ${obj_output}${obj_error}")
endif()
if(NOT EXISTS "${OUT_OBJ}")
    message(FATAL_ERROR "brepstudio-cli convert --format obj wrote no output file")
endif()
if(NOT obj_output MATCHES "format: obj")
    message(FATAL_ERROR "the convert result did not name the explicit format: ${obj_output}")
endif()
file(READ "${OUT_OBJ}" obj_content)
if(NOT obj_content MATCHES "v " OR NOT obj_content MATCHES "f ")
    message(FATAL_ERROR "the explicit-format output is not OBJ text")
endif()

# --encoding text on a format with no text variant is refused before any work, writes nothing and exits 2.
execute_process(
    COMMAND "${CLI}" --no-config exec --format json convert "${IN_STEP}" "${REFUSED_TEXT}" --format obj --encoding text
    RESULT_VARIABLE refused_text_result
    OUTPUT_VARIABLE refused_text_output
    ERROR_VARIABLE refused_text_error)
if(NOT refused_text_result EQUAL 2)
    message(FATAL_ERROR "a text encoding for a format without one must be a usage error (${refused_text_result}): ${refused_text_output}${refused_text_error}")
endif()
if(NOT refused_text_output MATCHES "\"status\":\"invalid_arguments\"")
    message(FATAL_ERROR "the refusal document does not carry the caller-error status: ${refused_text_output}")
endif()
if(EXISTS "${REFUSED_TEXT}")
    message(FATAL_ERROR "a refused conversion still wrote its output file")
endif()

# An output path whose extension names no format and no --format is a caller error too.
execute_process(
    COMMAND "${CLI}" --no-config exec --format json convert "${IN_STEP}" "${REFUSED_FORMAT}"
    RESULT_VARIABLE refused_format_result
    OUTPUT_VARIABLE refused_format_output
    ERROR_VARIABLE refused_format_error)
if(NOT refused_format_result EQUAL 2)
    message(FATAL_ERROR "an output path naming no format must be a usage error (${refused_format_result}): ${refused_format_output}${refused_format_error}")
endif()
if(NOT refused_format_output MATCHES "\"status\":\"invalid_arguments\"")
    message(FATAL_ERROR "the no-format refusal does not carry the caller-error status: ${refused_format_output}")
endif()
if(EXISTS "${REFUSED_FORMAT}")
    message(FATAL_ERROR "an unresolved format still wrote its output file")
endif()
