# A processing command declares the document it acts on: one-shot `simplify` has no current document, so dispatch
# answers NotApplicable before the body runs (meshstudio.md R4). The assertion reads the MACHINE contract - the process
# exit code (3) and the --json status document - and never the human sentence: the sentence is translated into the
# user's UI language, so a test that greps for its English words passes only on an English machine (G4: the exit code
# is the ABI, a message is not).
execute_process(
    COMMAND "${CLI}" --no-config exec --format json simplify
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error)
if(NOT result EQUAL 3)
    message(FATAL_ERROR "a processing command with no document must be NotApplicable (exit 3), got ${result}: ${output}${error}")
endif()
if(NOT output MATCHES "\"status\":\"not_applicable\"")
    message(FATAL_ERROR "the refusal document does not carry the not-applicable status: ${output}")
endif()
