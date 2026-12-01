# Writes a one-triangle OBJ, runs `meshstudio-cli convert in.obj out.stl --encoding text`, and fails unless the
# output is a non-empty ASCII STL. The arguments are the command's declared grammar (positional input/output,
# --encoding), so this pins both the operation and the way the CLI advertises it.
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
