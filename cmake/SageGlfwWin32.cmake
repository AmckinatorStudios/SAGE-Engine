function(sage_patch_glfw_win32)
    # GLFW 3.4 reads a process-local pointer from the active HWND. Windows can
    # return another process's HWND when GUI threads share an input queue.
    # Compile a corrected copy so shared and offline FetchContent sources stay intact.
    set(source "${glfw_SOURCE_DIR}/src/win32_window.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" code)
    set(original [=[    handle = GetActiveWindow();
    if (handle)
    {
        window = GetPropW(handle, L"GLFW");
        if (window)]=])
    set(corrected [=[    handle = GetActiveWindow();
    if (handle)
    {
        for (window = _glfw.windowListHead; window; window = window->next)
        {
            if (window->win32.handle == handle)
                break;
        }
        if (window)]=])
    string(REPLACE "${original}" "${corrected}" patched "${code}")
    get_target_property(sources glfw SOURCES)
    if (patched STREQUAL code OR NOT "win32_window.c" IN_LIST sources)
        message(FATAL_ERROR "Review the Win32 active-window fix for this version of GLFW")
    endif()
    set(output "${CMAKE_CURRENT_BINARY_DIR}/sage_glfw/win32_window.c")
    file(CONFIGURE OUTPUT "${output}" CONTENT "${patched}" @ONLY)
    list(REMOVE_ITEM sources win32_window.c)
    set_property(TARGET glfw PROPERTY SOURCES "${sources}")
    target_sources(glfw PRIVATE "${output}")
endfunction()
