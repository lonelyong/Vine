# F7 (appfw-close-and-quit.md): the quit policy decides what a stop request does while work runs.
#
# Three process-level facts, all through test_plugin's `test_wait` (which prints "test_wait: started" / "cancelled"
# and takes a duration in seconds):
#   1. --on-quit=wait lets the work finish and exits with the work's own code (0), not 130;
#   2. a SECOND request escalates: the work is cancelled and the process exits 130;
#   3. SIGTERM is a quit request too: the default policy cancels and exits 143.
#
# POSIX only: delivering a signal to another process needs a shell; Windows has no SIGTERM.
if(NOT DEFINED CLI)
    message(FATAL_ERROR "StopPolicies.cmake: CLI is not set")
endif()
if(WIN32)
    message(STATUS "signal delivery to a child process uses a POSIX shell; skipped on Windows")
    return()
endif()

# $1 is the CLI path; the other $ markers are shell variables and must not be expanded by CMake (bracket argument).
set(wait_script [=[
"$1" --no-config --on-quit=wait exec test_wait 3 &
pid=$!
sleep 1
kill -INT "$pid"
wait "$pid"
status=$?
echo "exit:$status"
]=])

set(escalation_script [=[
"$1" --no-config --on-quit=wait exec test_wait 10 &
pid=$!
sleep 1
kill -INT "$pid"
sleep 0.3
kill -INT "$pid"
wait "$pid"
status=$?
echo "exit:$status"
]=])

set(terminate_script [=[
"$1" --no-config exec test_wait 10 &
pid=$!
sleep 1
kill -TERM "$pid"
wait "$pid"
status=$?
echo "exit:$status"
]=])

function(run_policy_case name script expect_cancelled expect_status)
    execute_process(
        COMMAND /bin/sh -c "${script}" sh "${CLI}"
        RESULT_VARIABLE harness_status
        OUTPUT_VARIABLE output
        ERROR_VARIABLE errors)
    if(NOT harness_status EQUAL 0)
        message(FATAL_ERROR "${name}: the signal harness failed (${harness_status}):\n${errors}")
    endif()
    if(NOT output MATCHES "test_wait: started")
        message(FATAL_ERROR "${name}: test_wait never started:\n${output}\n${errors}")
    endif()
    if(expect_cancelled)
        if(NOT output MATCHES "test_wait: cancelled")
            message(FATAL_ERROR "${name}: the work was not cancelled:\n${output}\n${errors}")
        endif()
    elseif(output MATCHES "test_wait: cancelled")
        message(FATAL_ERROR "${name}: the work was cancelled although the policy waits:\n${output}\n${errors}")
    endif()
    if(NOT output MATCHES "exit:${expect_status}")
        message(FATAL_ERROR "${name}: expected exit ${expect_status}:\n${output}\n${errors}")
    endif()
endfunction()

run_policy_case("wait serves the request by finishing the work" "${wait_script}" FALSE 0)
run_policy_case("a second request escalates to cancel" "${escalation_script}" TRUE 130)
run_policy_case("SIGTERM cancels by default" "${terminate_script}" TRUE 143)

message(STATUS "F7: wait, escalation and SIGTERM all answered by the quit policy")
