# Writes a one-triangle OBJ, runs `meshstudio-cli convert in.obj out.stl --encoding text`, and fails unless the
# output is a non-empty ASCII STL. The arguments are the command's declared grammar (positional input/output,
# --encoding), so this pins both the operation and the way the CLI advertises it.
file(WRITE "${IN_OBJ}" "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n")

execute_process(
    COMMAND "${CLI}" --no-config exec convert "${IN_OBJ}" "${OUT_STL}" --encoding text
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli convert failed (${result}): ${error}")
endif()
if(NOT EXISTS "${OUT_STL}")
    message(FATAL_ERROR "meshstudio-cli convert wrote no output file")
endif()
file(READ "${OUT_STL}" head LIMIT 5)
if(NOT head MATCHES "solid")
    message(FATAL_ERROR "the output is not an ASCII STL (starts with '${head}')")
endif()

# The success result also names the format it resolved: when --format is omitted the extension chose it, and the
# caller must be able to read what the bytes are without re-deriving the rule.
if(NOT output MATCHES "format: stl")
    message(FATAL_ERROR "the convert result did not name the resolved format: ${output}")
endif()

# A value the domain does not have is refused as a caller error: --encoding text on a format with no text variant.
# The assertion reads the MACHINE contract - the exit code and the --json status document - and never the human
# sentence: the sentence is translated into the user's UI language, so grepping its English words would pass only on an
# English machine (G4: the exit code is the ABI, a message is not).
set(REFUSED "${OUT_STL}.refused.gltf")
execute_process(
    COMMAND "${CLI}" --no-config exec --format json convert "${IN_OBJ}" "${REFUSED}" --encoding text
    RESULT_VARIABLE refused_result
    OUTPUT_VARIABLE refused_output
    ERROR_VARIABLE refused_error)
if(NOT refused_result EQUAL 2)
    message(FATAL_ERROR "a text encoding for a format without one must be a usage error (${refused_result}): ${refused_output}${refused_error}")
endif()
if(NOT refused_output MATCHES "\"status\":\"invalid_arguments\"")
    message(FATAL_ERROR "the refusal document does not carry the caller-error status: ${refused_output}")
endif()
if(EXISTS "${REFUSED}")
    message(FATAL_ERROR "a refused conversion still wrote its output file")
endif()

# The machine contract: under --json stdout is exactly one document carrying the declared outputs in their declared
# kinds. The declaration is what the caller reads; this run proves the renderer and the command agree.
set(JSON_STL "${OUT_STL}.json.stl")
execute_process(
    COMMAND "${CLI}" --no-config exec --format json convert "${IN_OBJ}" "${JSON_STL}" --encoding text
    RESULT_VARIABLE json_result
    OUTPUT_VARIABLE json_output
    ERROR_VARIABLE json_error)
if(NOT json_result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli --json convert failed (${json_result}): ${json_output}${json_error}")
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
