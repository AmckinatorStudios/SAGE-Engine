cmake_minimum_required(VERSION 3.18)

string(RANDOM LENGTH 12 suffix)
set(work_dir "${WORK_ROOT}/${suffix}")
file(MAKE_DIRECTORY "${work_dir}")

# Run in an empty directory so neither the working directory nor PATH supplies MinGW DLLs.
set(ENV{PATH} "$ENV{SystemRoot}/System32;$ENV{SystemRoot}")
set(ENV{XDG_CONFIG_HOME} "${work_dir}/config")
unset(ENV{SAGE_EDITOR_SELFTEST})
unset(ENV{SAGE_EDITOR_OPEN_PROJECT})
set(ENV{SAGE_BACKEND} "OpenGL")
set(ENV{SAGE_SHOW_LAUNCHER} "1")
set(ENV{SAGE_SCREENSHOT_AT_FRAME} "3")
set(ENV{SAGE_SCREENSHOT_PATH} "${work_dir}/startup.png")
set(ENV{SAGE_EDITOR_WINDOW} "800x600")

execute_process(COMMAND "${EDITOR}" WORKING_DIRECTORY "${work_dir}"
    TIMEOUT 30 RESULT_VARIABLE result)
if (NOT result STREQUAL "0" OR NOT EXISTS "${work_dir}/startup.png")
    message(FATAL_ERROR "SageEditor did not render and exit with a system-only PATH (${result}). Logs: ${work_dir}")
endif()
message(STATUS "SageEditor rendered and exited with a system-only PATH. Logs: ${work_dir}")
