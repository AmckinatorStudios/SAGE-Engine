cmake_minimum_required(VERSION 3.18)

get_filename_component(editor_dir "${EXECUTABLE}" DIRECTORY)
get_filename_component(compiler_dir "${COMPILER}" DIRECTORY)
set(pending "${EXECUTABLE}")
set(staged)

# Follow MinGW imports transitively. A statically linked editor has nothing to copy.
while (pending)
    list(POP_FRONT pending binary)
    execute_process(COMMAND "${OBJDUMP}" -p "${binary}"
        RESULT_VARIABLE result OUTPUT_VARIABLE headers ERROR_VARIABLE error)
    if (NOT result STREQUAL "0")
        message(FATAL_ERROR "Cannot read MinGW imports in ${binary}: ${result} ${error}")
    endif()

    string(TOLOWER "${headers}" headers)
    string(REGEX MATCHALL "dll name:[ \t]+(libstdc\\+\\+-6|libgcc_s_[a-z0-9]+-[0-9]+|libwinpthread-[0-9]+)\\.dll"
        imports "${headers}")
    foreach (import IN LISTS imports)
        string(REGEX REPLACE "^dll name:[ \t]+" "" dll "${import}")
        if (dll IN_LIST staged)
            continue()
        endif()
        execute_process(COMMAND "${COMPILER}" "-print-file-name=${dll}"
            RESULT_VARIABLE result OUTPUT_VARIABLE source OUTPUT_STRIP_TRAILING_WHITESPACE)
        if (NOT result STREQUAL "0" OR NOT IS_ABSOLUTE "${source}" OR NOT EXISTS "${source}")
            # Some native MinGW distributions put DLLs in bin/ outside GCC's library search path.
            set(source "${compiler_dir}/${dll}")
        endif()
        if (NOT EXISTS "${source}")
            message(FATAL_ERROR "${binary} imports ${dll}, but ${COMPILER} cannot locate it")
        endif()
        execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${source}" "${editor_dir}/${dll}"
            RESULT_VARIABLE result)
        if (NOT result STREQUAL "0")
            message(FATAL_ERROR "Cannot stage ${source} in ${editor_dir}: ${result}")
        endif()
        list(APPEND staged "${dll}")
        list(APPEND pending "${source}")
    endforeach()
endwhile()
