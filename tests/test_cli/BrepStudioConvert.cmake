# Drives `brepstudio-cli convert` end to end: a STEP box fixture becomes a text STL (format from the output
# extension), then an OBJ via an explicit `--format` even though the output extension names nothing. `convert` is an
# explicit standalone product action (not a session command), so the process uses it directly without `exec`. It also
# asserts the machine contract: a text encoding on a format without one, and a path naming no format, are caller errors
# (exit 2) that write nothing.
execute_process(
    COMMAND "${FIXTURE}" "${IN_STEP}"
    RESULT_VARIABLE fixture_result
    OUTPUT_VARIABLE fixture_output
    ERROR_VARIABLE fixture_error)
if(NOT fixture_result EQUAL 0)
    message(FATAL_ERROR "BrepStepFixture failed (${fixture_result}): ${fixture_output}${fixture_error}")
endif()

execute_process(
    COMMAND "${CLI}" convert "${IN_STEP}" "${OUT_STL}" --encoding text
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

# The machine result document is the script contract for a product action: one JSON object on stdout with the
# declared outputs in declaration order.
set(OUT_STL_MACHINE "${OUT_STL}.machine.stl")
execute_process(
    COMMAND "${CLI}" convert "${IN_STEP}" "${OUT_STL_MACHINE}" --encoding text --result-format json
    RESULT_VARIABLE machine_result
    OUTPUT_VARIABLE machine_output
    ERROR_VARIABLE machine_error)
if(NOT machine_result EQUAL 0)
    message(FATAL_ERROR "brepstudio-cli convert --result-format json failed (${machine_result}): ${machine_output}${machine_error}")
endif()
if(NOT EXISTS "${OUT_STL_MACHINE}")
    message(FATAL_ERROR "the machine-result conversion wrote no output file")
endif()
if(NOT machine_output MATCHES "\"schema\":1" OR NOT machine_output MATCHES "\"status\":\"success\"")
    message(FATAL_ERROR "the machine result document is not a success document: ${machine_output}")
endif()
if(NOT machine_output MATCHES "\"name\":\"format\"" OR NOT machine_output MATCHES "\"value\":\"stl\"")
    message(FATAL_ERROR "the machine result document lost the declared format output: ${machine_output}")
endif()

# An explicit --format overrides the output extension: the path names nothing, the action writes the named OBJ.
execute_process(
    COMMAND "${CLI}" convert "${IN_STEP}" "${OUT_OBJ}" --format obj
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

# Per-part materials reach the OBJ/MTL pair through the CLI's --materials choice.
set(OUT_OBJ_PARTS "${OUT_OBJ}.parts.obj")
set(OUT_MTL_PARTS "${OUT_OBJ}.parts.mtl")
execute_process(
    COMMAND "${CLI}" convert "${IN_STEP}" "${OUT_OBJ_PARTS}" --format obj --materials per_part
    RESULT_VARIABLE parts_result
    OUTPUT_VARIABLE parts_output
    ERROR_VARIABLE parts_error)
if(NOT parts_result EQUAL 0)
    message(FATAL_ERROR "brepstudio-cli convert --materials per_part failed (${parts_result}): ${parts_output}${parts_error}")
endif()
if(NOT EXISTS "${OUT_OBJ_PARTS}" OR NOT EXISTS "${OUT_MTL_PARTS}")
    message(FATAL_ERROR "per-part OBJ conversion wrote no OBJ/MTL pair")
endif()
file(READ "${OUT_OBJ_PARTS}" parts_obj_content)
file(READ "${OUT_MTL_PARTS}" parts_mtl_content)
if(NOT parts_obj_content MATCHES "usemtl part_1_" OR parts_obj_content MATCHES "usemtl \\$Material_0")
    message(FATAL_ERROR "per-part OBJ did not bind the derived part material: ${parts_obj_content}")
endif()
if(NOT parts_mtl_content MATCHES "newmtl part_1_")
    message(FATAL_ERROR "per-part MTL did not define the derived part material: ${parts_mtl_content}")
endif()

# --encoding text on a format with no text variant is refused before any work, writes nothing and exits 2.
execute_process(
    COMMAND "${CLI}" convert "${IN_STEP}" "${REFUSED_TEXT}" --format obj --encoding text
    RESULT_VARIABLE refused_text_result
    OUTPUT_VARIABLE refused_text_output
    ERROR_VARIABLE refused_text_error)
if(NOT refused_text_result EQUAL 2)
    message(FATAL_ERROR "a text encoding for a format without one must be a usage error (${refused_text_result}): ${refused_text_output}${refused_text_error}")
endif()
if(EXISTS "${REFUSED_TEXT}")
    message(FATAL_ERROR "a refused conversion still wrote its output file")
endif()

# An output path whose extension names no format and no --format is a caller error too.
execute_process(
    COMMAND "${CLI}" convert "${IN_STEP}" "${REFUSED_FORMAT}"
    RESULT_VARIABLE refused_format_result
    OUTPUT_VARIABLE refused_format_output
    ERROR_VARIABLE refused_format_error)
if(NOT refused_format_result EQUAL 2)
    message(FATAL_ERROR "an output path naming no format must be a usage error (${refused_format_result}): ${refused_format_output}${refused_format_error}")
endif()
if(EXISTS "${REFUSED_FORMAT}")
    message(FATAL_ERROR "an unresolved format still wrote its output file")
endif()
