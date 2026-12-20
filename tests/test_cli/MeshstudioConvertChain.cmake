# Writes a 5x5-cell grid OBJ (50 triangles), runs the batch chain
# `meshstudio-cli convert in.obj out.stl --simplify 0.5 --normals smooth --encoding text`, and fails unless the
# written STL has FEWER facets than the input had triangles. That is the whole point of the chain: the two
# processing steps are the document commands' own operations applied before the export, not a second pipeline.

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

execute_process(
    COMMAND "${CLI}" --no-config exec convert "${IN_OBJ}" "${OUT_STL}" --simplify 0.5 --normals smooth --encoding text
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "meshstudio-cli convert --simplify --normals failed (${result}): ${error}")
endif()
if(NOT EXISTS "${OUT_STL}")
    message(FATAL_ERROR "meshstudio-cli convert wrote no output file")
endif()

file(READ "${OUT_STL}" stl)
string(REGEX MATCHALL "facet normal" facets "${stl}")
list(LENGTH facets facet_count)
if(facet_count LESS 1)
    message(FATAL_ERROR "the written STL holds no facet")
endif()
if(facet_count GREATER_EQUAL 50)
    message(FATAL_ERROR "simplify did not reduce the 50 input triangles (the output holds ${facet_count})")
endif()
