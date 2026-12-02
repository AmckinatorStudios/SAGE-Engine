# Контракты пула и нативных расширений проверяются без окна, GPU и Lua.
find_package(Threads REQUIRED)
set(lifecycle_core ${PROJECT_SOURCE_DIR}/engine/src/sage/core)
add_executable(sage_lifecycle_tests
    main.cpp
    ${PROJECT_SOURCE_DIR}/editor/src/PluginManager.cpp
    ${lifecycle_core}/EngineContextAccess.cpp
    ${lifecycle_core}/JobSystem.cpp
    ${lifecycle_core}/Log.cpp
    ${lifecycle_core}/Problems.cpp
    ${lifecycle_core}/CrashHandler.cpp
    ${lifecycle_core}/Paths.cpp
)
target_compile_features(sage_lifecycle_tests PRIVATE cxx_std_17)
target_include_directories(sage_lifecycle_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/engine/src ${PROJECT_SOURCE_DIR}/editor/src
    ${PROJECT_SOURCE_DIR}/tests)
target_link_libraries(sage_lifecycle_tests PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(sage_lifecycle_tests PRIVATE dbghelp)
endif()

foreach(probe IN ITEMS first second)
    add_library(sage_lifecycle_fixture_${probe} MODULE plugin.cpp)
    target_compile_features(sage_lifecycle_fixture_${probe} PRIVATE cxx_std_17)
    target_include_directories(sage_lifecycle_fixture_${probe} PRIVATE ${PROJECT_SOURCE_DIR}/editor/src)
endforeach()
target_compile_definitions(sage_lifecycle_fixture_first PRIVATE PROBE_ID="1")
target_compile_definitions(sage_lifecycle_fixture_second PRIVATE PROBE_ID="2")
add_dependencies(sage_lifecycle_tests sage_lifecycle_fixture_first sage_lifecycle_fixture_second)
add_test(NAME sage_lifecycle_tests COMMAND sage_lifecycle_tests
    $<TARGET_FILE:sage_lifecycle_fixture_first> $<TARGET_FILE:sage_lifecycle_fixture_second>)
set_tests_properties(sage_lifecycle_tests PROPERTIES TIMEOUT 30)
