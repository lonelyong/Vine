# Writes a one-triangle OBJ, runs `meshstudio-cli convert in.obj out.stl --encoding text` as an explicit standalone
# product action, and fails unless the output is a non-empty ASCII STL. The arguments are the action's explicit
# input/output/format/encoding grammar, so this pins both the conversion and the way the CLI exposes it.
file(WRITE "${IN_OBJ}" "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n")

# `convert` means format conversion only: its generated help names the shared conversion options and never advertises
# processing switches, which belong to the separate `simplify` and `generate-normals` file actions (and the
# underscore-named session commands).
execute_process(
    COMMAND "${CLI}" convert --help
    RESULT_VARIABLE help_result
    OUTPUT_VARIABLE help_output
    ERROR_VARIABLE help_error)
if(NOT help_result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli convert --help failed (${help_result}): ${help_output}${help_error}")
endif()
if(NOT help_output MATCHES "--format" OR NOT help_output MATCHES "--encoding")
    message(FATAL_ERROR "convert help does not name the shared conversion options: ${help_output}")
endif()
if(help_output MATCHES "--simplify" OR help_output MATCHES "--normals")
    message(FATAL_ERROR "convert help advertises processing options; convert is format conversion only: ${help_output}")
endif()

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
    COMMAND "${CLI}" convert "${IN_OBJ}" "${MACHINE_OUT}" --encoding text --result-format json
    RESULT_VARIABLE machine_result
    OUTPUT_VARIABLE machine_output
    ERROR_VARIABLE machine_error)
if(NOT machine_result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli convert --result-format json failed (${machine_result}): ${machine_output}${machine_error}")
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

# Processing is not part of conversion: `--simplify` and `--normals` are undeclared options of `convert`, refused at
# parse time. With a trailing --result-format json that refusal is still one JSON answer on stdout, with the usage error status
# and no output file.
set(REFUSED_PROCESSING_MACHINE "${OUT_STL}.refused_processing_machine.stl")
execute_process(
    COMMAND "${CLI}" convert "${IN_OBJ}" "${REFUSED_PROCESSING_MACHINE}" --simplify 0 --result-format json
    RESULT_VARIABLE processing_machine_result
    OUTPUT_VARIABLE processing_machine_output
    ERROR_VARIABLE processing_machine_error)
if(NOT processing_machine_result EQUAL 2)
    message(FATAL_ERROR "a machine-result processing-option refusal must exit 2 (${processing_machine_result}): ${processing_machine_output}${processing_machine_error}")
endif()
if(NOT processing_machine_output MATCHES "\"status\":\"invalid_arguments\"")
    message(FATAL_ERROR "the machine refusal document does not carry invalid_arguments: ${processing_machine_output}")
endif()
if(NOT processing_machine_output MATCHES "unknown parameter --simplify")
    message(FATAL_ERROR "the machine refusal document does not name the undeclared processing option: ${processing_machine_output}")
endif()
if(EXISTS "${REFUSED_PROCESSING_MACHINE}")
    message(FATAL_ERROR "a machine-result processing-option refusal still wrote its output file")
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

# The other processing switch is refused the same way in text mode: conversion stays format-only, and processing is
# the file actions' or session commands' job.
set(REFUSED_NORMALS "${OUT_STL}.refused_normals.stl")
execute_process(
    COMMAND "${CLI}" convert "${IN_OBJ}" "${REFUSED_NORMALS}" --normals smooth
    RESULT_VARIABLE normals_result
    OUTPUT_VARIABLE normals_output
    ERROR_VARIABLE normals_error)
if(NOT normals_result EQUAL 2)
    message(FATAL_ERROR "an undeclared --normals option must be a usage error (${normals_result}): ${normals_output}${normals_error}")
endif()
if(NOT normals_error MATCHES "unknown parameter --normals")
    message(FATAL_ERROR "the refusal did not name the undeclared --normals option: ${normals_error}")
endif()
if(EXISTS "${REFUSED_NORMALS}")
    message(FATAL_ERROR "a refused processing option still wrote its output file")
endif()
