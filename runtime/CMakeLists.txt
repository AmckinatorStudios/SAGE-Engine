# SagePlayer — универсальный рантайм игр, собранных в редакторе (см.
# src/PlayerLayer.h). Структурно это «игра» на движке (sage_add_game), только
# контент приходит не из кода, а из проекта редактора (project.sageproj).
sage_add_game(
    NAME SagePlayer
    SOURCES
        src/main.cpp
        src/PlayerLayer.cpp
        src/PlayerLayer_Render.cpp
        src/PlayerLayer_Scene.cpp
    ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets
)
# Чтение project.sageproj (имя игры) — nlohmann приватен у движка.
target_link_libraries(SagePlayer PRIVATE nlohmann_json::nlohmann_json)

# Export copies player-side DLLs, just as it copies the editor's staged runtime.
if (MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set(player_mingw_runtime_script "${SAGE_ENGINE_ROOT}/cmake/windows/StageMinGWRuntime.cmake")
    set_property(TARGET SagePlayer APPEND PROPERTY LINK_DEPENDS "${player_mingw_runtime_script}")
    add_custom_command(TARGET SagePlayer POST_BUILD
        COMMAND "${CMAKE_COMMAND}"
                "-DEXECUTABLE=$<TARGET_FILE:SagePlayer>"
                "-DCOMPILER=${CMAKE_CXX_COMPILER}"
                "-DOBJDUMP=${CMAKE_OBJDUMP}"
                -P "${player_mingw_runtime_script}"
        COMMENT "Staging MinGW runtime DLLs next to SagePlayer"
        VERBATIM)
endif()
