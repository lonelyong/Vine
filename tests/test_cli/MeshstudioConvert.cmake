# Writes a one-triangle OBJ, runs `meshstudio-cli convert in.obj out.stl --encoding text` as an explicit standalone
# product action, and fails unless the output is a non-empty ASCII STL. The arguments are the action's explicit
# input/output/configuration grammar, so this pins both the operation and the way the CLI exposes it.
file(WRITE "${IN_OBJ}" "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n")

execute_process(
    COMMAND "${CLI}" convert "${IN_OBJ}" "${OUT_STL}" --encoding text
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

# The machine result document is the script contract: one JSON object on stdout for the run, with the action's
# declared output names, kinds and values in declaration order.
set(MACHINE_OUT "${OUT_STL}.machine.stl")
execute_process(
    COMMAND "${CLI}" --result-format json convert "${IN_OBJ}" "${MACHINE_OUT}" --encoding text
    RESULT_VARIABLE machine_result
    OUTPUT_VARIABLE machine_output
    ERROR_VARIABLE machine_error)
if(NOT machine_result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli --result-format json convert failed (${machine_result}): ${machine_output}${machine_error}")
endif()
if(NOT EXISTS "${MACHINE_OUT}")
    message(FATAL_ERROR "the machine-result conversion wrote no output file")
endif()
if(NOT machine_output MATCHES "\"schema\":1")
    message(FATAL_ERROR "the machine result document carries no schema: ${machine_output}")
endif()
if(NOT machine_output MATCHES "\"status\":\"success\"")
    message(FATAL_ERROR "the machine result document does not report success: ${machine_output}")
endif()
if(NOT machine_output MATCHES "\"name\":\"format\"" OR NOT machine_output MATCHES "\"value\":\"stl\"")
    message(FATAL_ERROR "the machine result document lost the declared format output: ${machine_output}")
endif()

# A parse-time refusal under --result-format json is still one JSON answer on stdout, with the usage error status and
# no output file.
set(REFUSED_RATIO_MACHINE "${OUT_STL}.refused_ratio_machine.stl")
execute_process(
    COMMAND "${CLI}" --result-format json convert "${IN_OBJ}" "${REFUSED_RATIO_MACHINE}" --simplify 0
    RESULT_VARIABLE ratio_machine_result
    OUTPUT_VARIABLE ratio_machine_output
    ERROR_VARIABLE ratio_machine_error)
if(NOT ratio_machine_result EQUAL 2)
    message(FATAL_ERROR "a machine-result ratio refusal must exit 2 (${ratio_machine_result}): ${ratio_machine_output}${ratio_machine_error}")
endif()
if(NOT ratio_machine_output MATCHES "\"status\":\"invalid_arguments\"")
    message(FATAL_ERROR "the machine refusal document does not carry invalid_arguments: ${ratio_machine_output}")
endif()
if(EXISTS "${REFUSED_RATIO_MACHINE}")
    message(FATAL_ERROR "a machine-result ratio refusal still wrote its output file")
endif()

# A value the domain does not have is refused as a caller error: --encoding text on a format with no text variant.
set(REFUSED "${OUT_STL}.refused.gltf")
execute_process(
    COMMAND "${CLI}" convert "${IN_OBJ}" "${REFUSED}" --encoding text
    RESULT_VARIABLE refused_result
    OUTPUT_VARIABLE refused_output
    ERROR_VARIABLE refused_error)
if(NOT refused_result EQUAL 2)
    message(FATAL_ERROR "a text encoding for a format without one must be a usage error (${refused_result}): ${refused_output}${refused_error}")
endif()
if(EXISTS "${REFUSED}")
    message(FATAL_ERROR "a refused conversion still wrote its output file")
endif()

# A batch-processing option is part of the action's own configuration and is validated before any work: the ratio
# domain is the kit's (0, 1], so zero is a caller error and writes nothing.
set(REFUSED_RATIO "${OUT_STL}.refused_ratio.stl")
execute_process(
    COMMAND "${CLI}" convert "${IN_OBJ}" "${REFUSED_RATIO}" --simplify 0
    RESULT_VARIABLE ratio_result
    OUTPUT_VARIABLE ratio_output
    ERROR_VARIABLE ratio_error)
if(NOT ratio_result EQUAL 2)
    message(FATAL_ERROR "a ratio outside (0, 1] must be a usage error (${ratio_result}): ${ratio_output}${ratio_error}")
endif()
if(EXISTS "${REFUSED_RATIO}")
    message(FATAL_ERROR "a refused ratio still wrote its output file")
endif()
