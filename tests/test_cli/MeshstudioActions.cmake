# Drives the standalone MeshStudio processing actions end to end: `simplify` and `generate-normals` each read a file,
# apply one operation and write the processed mesh. The actions are explicit product actions, not options of `convert`.

set(obj "")
foreach(z RANGE 0 5)
    foreach(x RANGE 0 5)
        string(APPEND obj "v ${x} 0 ${z}\n")
    endforeach()
endforeach()
foreach(z RANGE 0 4)
    foreach(x RANGE 0 4)
        math(EXPR a "${z} * 6 + ${x} + 1")
        math(EXPR b "${z} * 6 + ${x} + 2")
        math(EXPR c "${z} * 6 + ${x} + 7")
        math(EXPR d "${z} * 6 + ${x} + 8")
        string(APPEND obj "f ${a} ${c} ${b}\nf ${b} ${c} ${d}\n")
    endforeach()
endforeach()
file(WRITE "${IN_OBJ}" "${obj}")

# `simplify` takes the input, the output, the shared format/encoding options and its own ratio.
execute_process(
    COMMAND "${CLI}" simplify "${IN_OBJ}" "${OUT_SIMPLIFY}" --ratio 0.5 --encoding text
    RESULT_VARIABLE simplify_result
    OUTPUT_VARIABLE simplify_output
    ERROR_VARIABLE simplify_error)
if(NOT simplify_result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli simplify failed (${simplify_result}): ${simplify_output}${simplify_error}")
endif()
if(NOT EXISTS "${OUT_SIMPLIFY}")
    message(FATAL_ERROR "meshstudio-cli simplify wrote no output file")
endif()
if(NOT simplify_output MATCHES "format: stl")
    message(FATAL_ERROR "the simplify result did not name the resolved format: ${simplify_output}")
endif()
file(READ "${OUT_SIMPLIFY}" simplify_stl)
string(REGEX MATCHALL "facet normal" simplify_facets "${simplify_stl}")
list(LENGTH simplify_facets simplify_count)
if(simplify_count LESS 1)
    message(FATAL_ERROR "the simplified STL holds no facet")
endif()
if(simplify_count GREATER_EQUAL 50)
    message(FATAL_ERROR "simplify did not reduce the 50 input triangles (the output holds ${simplify_count})")
endif()

# The shared machine result document applies to every file action: a processing action reports the same declared
# outputs as `convert` while applying its own operation.
set(simplify_machine "${OUT_SIMPLIFY}.machine.stl")
execute_process(
    COMMAND "${CLI}" simplify "${IN_OBJ}" "${simplify_machine}" --ratio 0.5 --encoding text --result-format json
    RESULT_VARIABLE simplify_machine_result
    OUTPUT_VARIABLE simplify_machine_output
    ERROR_VARIABLE simplify_machine_error)
if(NOT simplify_machine_result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli simplify --result-format json failed (${simplify_machine_result}): ${simplify_machine_output}${simplify_machine_error}")
endif()
if(NOT EXISTS "${simplify_machine}")
    message(FATAL_ERROR "the machine-result simplify wrote no output file")
endif()
if(NOT simplify_machine_output MATCHES "\"schema\":1" OR NOT simplify_machine_output MATCHES "\"status\":\"success\"")
    message(FATAL_ERROR "the simplify machine result document is not a successful schema document: ${simplify_machine_output}")
endif()
if(NOT simplify_machine_output MATCHES "\"name\":\"format\"" OR NOT simplify_machine_output MATCHES "\"value\":\"stl\"")
    message(FATAL_ERROR "the simplify machine result document lost the declared format output: ${simplify_machine_output}")
endif()

# Boundary preservation is part of the simplify action's grammar and still reduces the interior of the same grid.
execute_process(
    COMMAND "${CLI}" simplify "${IN_OBJ}" "${OUT_SIMPLIFY_PRESERVE}" --ratio 0.5 --boundary preserve --encoding text
    RESULT_VARIABLE simplify_preserve_result
    OUTPUT_VARIABLE simplify_preserve_output
    ERROR_VARIABLE simplify_preserve_error)
if(NOT simplify_preserve_result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli simplify --boundary preserve failed (${simplify_preserve_result}): ${simplify_preserve_output}${simplify_preserve_error}")
endif()
if(NOT EXISTS "${OUT_SIMPLIFY_PRESERVE}")
    message(FATAL_ERROR "meshstudio-cli simplify --boundary preserve wrote no output file")
endif()
file(READ "${OUT_SIMPLIFY_PRESERVE}" simplify_preserve_stl)
string(REGEX MATCHALL "facet normal" simplify_preserve_facets "${simplify_preserve_stl}")
list(LENGTH simplify_preserve_facets simplify_preserve_count)
if(simplify_preserve_count LESS 1 OR simplify_preserve_count GREATER_EQUAL 50)
    message(FATAL_ERROR "simplify --boundary preserve did not reduce the 50 input triangles (the output holds ${simplify_preserve_count})")
endif()

# `generate-normals` is its own action and takes `--mode`; the output is a real STL naming its resolved format.
execute_process(
    COMMAND "${CLI}" generate-normals "${IN_OBJ}" "${OUT_NORMALS}" --mode flat --encoding text
    RESULT_VARIABLE normals_result
    OUTPUT_VARIABLE normals_output
    ERROR_VARIABLE normals_error)
if(NOT normals_result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli generate-normals failed (${normals_result}): ${normals_output}${normals_error}")
endif()
if(NOT EXISTS "${OUT_NORMALS}")
    message(FATAL_ERROR "meshstudio-cli generate-normals wrote no output file")
endif()
if(NOT normals_output MATCHES "format: stl")
    message(FATAL_ERROR "the generate-normals result did not name the resolved format: ${normals_output}")
endif()
file(READ "${OUT_NORMALS}" normals_stl)
string(REGEX MATCHALL "facet normal" normals_facets "${normals_stl}")
if(normals_facets STREQUAL "")
    message(FATAL_ERROR "the generated-normal STL holds no facet")
endif()

# `--mode auto` combines the crease angle and the weighting choice in the same declared action.
execute_process(
    COMMAND "${CLI}" generate-normals "${IN_OBJ}" "${OUT_NORMALS_AUTO}" --mode auto --crease_angle 45 --weighting uniform --encoding text
    RESULT_VARIABLE normals_auto_result
    OUTPUT_VARIABLE normals_auto_output
    ERROR_VARIABLE normals_auto_error)
if(NOT normals_auto_result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli generate-normals --mode auto failed (${normals_auto_result}): ${normals_auto_output}${normals_auto_error}")
endif()
if(NOT EXISTS "${OUT_NORMALS_AUTO}")
    message(FATAL_ERROR "generate-normals --mode auto wrote no output file")
endif()
file(READ "${OUT_NORMALS_AUTO}" normals_auto_stl)
string(REGEX MATCHALL "facet normal" normals_auto_facets "${normals_auto_stl}")
if(normals_auto_facets STREQUAL "")
    message(FATAL_ERROR "the auto-smoothed STL holds no facet")
endif()

# The ratio domain is the kit's: zero is refused by the action's declaration before any work and writes nothing.
set(refused_ratio "${OUT_SIMPLIFY}.refused.stl")
execute_process(
    COMMAND "${CLI}" simplify "${IN_OBJ}" "${refused_ratio}" --ratio 0
    RESULT_VARIABLE ratio_result
    OUTPUT_VARIABLE ratio_output
    ERROR_VARIABLE ratio_error)
if(NOT ratio_result EQUAL 2)
    message(FATAL_ERROR "a ratio outside (0, 1] must be a usage error (${ratio_result}): ${ratio_output}${ratio_error}")
endif()
if(EXISTS "${refused_ratio}")
    message(FATAL_ERROR "a refused ratio still wrote its output file")
endif()

# The normals mode is a declared choice: an unknown mode is a usage error and writes nothing.
set(refused_mode "${OUT_NORMALS}.refused.stl")
execute_process(
    COMMAND "${CLI}" generate-normals "${IN_OBJ}" "${refused_mode}" --mode diagonal
    RESULT_VARIABLE mode_result
    OUTPUT_VARIABLE mode_output
    ERROR_VARIABLE mode_error)
if(NOT mode_result EQUAL 2)
    message(FATAL_ERROR "an unknown normals mode must be a usage error (${mode_result}): ${mode_output}${mode_error}")
endif()
if(EXISTS "${refused_mode}")
    message(FATAL_ERROR "a refused mode still wrote its output file")
endif()
