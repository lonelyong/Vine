# T11: SIGINT cancels the live command chain and the process exits 130 (app-vntest-cli.md F8).
#
# The fixture is test_plugin's `test_wait`, which sleeps with its execution stop token and prints
# "test_wait: started" / "test_wait: cancelled". The markers are what separate the watcher's path from the default
# SIGINT action: a killed process also makes the shell report 130, but it never prints "cancelled".
#
# POSIX only: delivering Ctrl-C to another process on Windows needs GenerateConsoleCtrlEvent and a new process group,
# which this script does not model.
if(NOT DEFINED CLI)
    message(FATAL_ERROR "SigintCancels.cmake: CLI is not set")
endif()
if(WIN32)
    message(STATUS "SIGINT delivery to a child process uses a POSIX shell; skipped on Windows")
    return()
endif()

# $1 is the CLI path; the other $ markers are shell variables and must not be expanded by CMake (bracket argument).
set(script [=[
"$1" --no-config exec test_wait &
pid=$!
sleep 2
kill -INT "$pid"
wait "$pid"
status=$?
echo "exit:$status"
]=])

execute_process(
    COMMAND /bin/sh -c "${script}" sh "${CLI}"
    RESULT_VARIABLE harness_status
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)

if(NOT harness_status EQUAL 0)
    message(FATAL_ERROR "the signal harness failed (${harness_status}):\n${errors}")
endif()
if(NOT output MATCHES "test_wait: started")
    message(FATAL_ERROR "test_wait never started; the boot or the fixture command failed:\n${output}\n${errors}")
endif()
if(NOT output MATCHES "test_wait: cancelled")
    message(FATAL_ERROR
        "test_wait did not observe the cancellation: SIGINT took the default action (watcher not installed?) or the "
        "command did not honour its stop token.\n${output}\n${errors}")
endif()
if(NOT output MATCHES "exit:130")
    message(FATAL_ERROR "the process did not exit with 130:\n${output}\n${errors}")
endif()

message(STATUS "T11: SIGINT cancelled the live chain and the process exited 130")
