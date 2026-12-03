# ============================================================================
#  sage_tests — модульные тесты движка (математика/сериализация/анимация).
#  Быстрые, БЕЗ GL-контекста (в отличие от headless smoke-тестов в
#  scripts/ci_smoke_test.sh). Линкует sage::engine, регистрируется в CTest.
#  Собирается всегда; запуск — `ctest` или напрямую `./sage_tests`.
# ============================================================================
if (WIN32 AND GLFW_BUILD_WIN32)
    add_executable(sage_glfw_win32_focus_test window/Win32GlfwFocus.cpp)
    target_link_libraries(sage_glfw_win32_focus_test PRIVATE glfw)
    add_test(NAME sage_glfw_win32_focus_test COMMAND sage_glfw_win32_focus_test)
    set_tests_properties(sage_glfw_win32_focus_test PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)
endif()

add_executable(sage_tests
    main.cpp
    test_math.cpp
    test_context_binding.cpp
    test_context_resources.cpp
    test_blockbench_formats.cpp
    test_reset_default.cpp
    test_procedural.cpp
    test_script_modules.cpp
    test_character_bodies.cpp
    test_script_typing.cpp
    test_mesh_colliders.cpp
    test_character_level.cpp
    test_collider_edit.cpp
    test_display.cpp
    test_serialization.cpp
    test_scene_save_transaction.cpp
    test_zip.cpp
    test_animation.cpp
    test_animgraph.cpp
    test_anim_layers.cpp
    test_pivot.cpp
    test_hierarchy.cpp
    test_scene_visibility.cpp
    test_scripting.cpp
    test_robustness.cpp
    test_config.cpp
    test_paths.cpp
    test_ui.cpp
    test_ui_kit.cpp
    test_image_font.cpp
    test_user_content.cpp
    test_ui_skins.cpp
    test_ui_shape.cpp
    test_ui_scroll.cpp
    test_ui_controls.cpp
    test_ui_stage8.cpp
    test_vars_events.cpp
    test_signals.cpp
    test_environment.cpp
    test_lua_runner.cpp
    test_lua_simple.cpp
    test_lua_standard.cpp
    test_multi_script.cpp
    test_ai.cpp
    test_ai_lua.cpp
    test_ai_graph.cpp
    test_ai_graph_lua.cpp
    test_visual_script.cpp
    test_ai_concept.cpp
    test_ai_behavior.cpp
    test_input.cpp
    test_eventbus.cpp
    test_framegraph.cpp
    test_render_pipeline.cpp
    test_shadow_stability.cpp
    test_editor_theme.cpp
    test_lod.cpp
    test_resources.cpp
    test_sagelua.cpp
    test_sagelua_engine.cpp
    test_scene_lossless.cpp
    test_drag_order.cpp
    test_hierarchy_rows.cpp
    test_console_log.cpp
    test_scale_lock.cpp
    test_problems.cpp
    test_asset_ux.cpp
    test_plugins.cpp
    test_panel_registry.cpp
    test_scene_flow.cpp
    test_component_registry.cpp
    test_engine_lifetime.cpp
    test_format_version.cpp
    test_jobsystem.cpp
    test_net.cpp
    test_builtinphysics.cpp
    test_character.cpp
    test_physics.cpp
    test_physics_contact.cpp
    test_tween.cpp
    test_gi.cpp
    test_picking.cpp
    test_assetformat.cpp
    test_import.cpp
    test_glb.cpp
    test_modelmaterial.cpp
    test_terrain.cpp
    test_submesh.cpp
    test_texformat.cpp
    test_texturegen.cpp
    test_rhi.cpp
    test_pack.cpp
    test_components.cpp
    test_assetcache.cpp
    test_lighting.cpp
    test_scripting_lifecycle.cpp
    test_scripting_system.cpp
    test_project_startscene.cpp
    test_fbx.cpp
    test_audio.cpp
    test_game_info.cpp
    test_triggers.cpp
    test_particles.cpp
    test_clipfile.cpp
    test_editor_layouts.cpp
    test_dock_limits.cpp
    test_components_mesh_animation.cpp
    test_sky.cpp
    test_bench.cpp
    test_posteffect.cpp
    test_shader_params.cpp
    test_editorstate.cpp
    test_pathscope.cpp
    test_hotkeyscope.cpp
    test_copyname.cpp
    test_nineslice.cpp
    test_spritesheet.cpp
    test_script_api.cpp
    test_script_tasks.cpp
    test_cpu.cpp
    test_destroy_hierarchy.cpp
    test_propertyclip.cpp
    test_interface.cpp
    test_savegame.cpp
    test_colorpicker.cpp
    test_inspector_controls.cpp
    test_sprite_editor.cpp
    test_inspector_sections.cpp
    test_canvas_toolbar.cpp
    test_scene_layers.cpp
    test_editor_ui_kit.cpp
    test_external_game.cpp
    ../editor/src/ExternalGame.cpp
    test_primitives.cpp
    test_viewport_toolbar.cpp
    ../editor/src/panels/ViewportToolbarRules.cpp
    test_postchainui.cpp
    ../editor/src/PathScope.cpp
    ../editor/src/HotkeyScope.cpp
    ../editor/src/EditorSelection.cpp
    ../editor/src/DragSet.cpp
    ../editor/src/ConsoleLog.cpp
    ../editor/src/ProblemGroups.cpp
    ../editor/src/EditorHistory.cpp
    ../editor/src/Project.cpp
    # Выбор цвета и то, на чём он стоит (подписи, отступы меню, тема).
    ../editor/src/ui/ColorPicker.cpp
    ../editor/src/PostChainUi.cpp
    ../editor/src/ParticleUi.cpp
    ../editor/src/ui/UI.cpp
    ../editor/src/ui/UIStyle.cpp
    ../editor/src/EditorTheme.cpp
    ../editor/src/panels/settings/SettingsUi.cpp
    ../editor/src/EditorIcons.cpp
    ../editor/src/EditorPrefs.cpp
    ../editor/src/InspectorControls.cpp
    ../editor/src/InspectorControls_Vector.cpp
    ../editor/src/InspectorControls_Choice.cpp
    ../editor/src/InspectorControls_Layout.cpp
    ../editor/src/InspectorFields.cpp
    ../editor/src/sprite/SpriteEditModel.cpp
    ../editor/src/Localization.cpp
    # Плагины редактора на Lua: шаблоны и сторож проверяются без окна.
    ../editor/src/LuaPlugins.cpp
    ../editor/src/LogicKinds.cpp
    ../editor/src/LuaPlugins_Graph.cpp
    ../editor/src/aigraph/AiGraphExtensions.cpp
    ../editor/src/LuaPluginsFiles.cpp
    ../editor/src/ObjectCatalog.cpp
    ../editor/src/gizmo/ColliderEdit.cpp
    ../editor/src/EditorTools.cpp
    ../editor/src/gizmo/Handles.cpp
    ../editor/src/gizmo/ColliderHandles.cpp
    ../editor/src/gizmo/LightGizmo.cpp
    # Реестр панелей: регистрация, порядок меню, раскладка, сброс.
    ../editor/src/PanelRegistry.cpp
    ../editor/src/PanelWindows.cpp
    ../editor/src/ui/Commands.cpp
    # Поле «написать или выбрать» (события и методы в инспекторе).
    ../editor/src/ui/SuggestInput.cpp
)

target_include_directories(sage_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                                              ${CMAKE_CURRENT_SOURCE_DIR}/../editor/src)
# tinygltf — ради проверки разреженных аксессоров: она сверяет то, что отдаёт
# общий читатель (assets/import/GltfAccessor.h), а он работает с tinygltf::Model.
target_link_libraries(sage_tests PRIVATE sage::engine nlohmann_json::nlohmann_json tinygltf imgui imguizmo)

# Файлы-образцы (модели из чужих редакторов, на которых нашлись дефекты
# импорта) — путём в исходниках: копировать их рядом с тестом незачем.
target_compile_definitions(sage_tests PRIVATE SAGE_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

add_test(NAME sage_tests COMMAND sage_tests)
# Focused CPU lifecycle/resource contracts; no editor frontend or window.
add_executable(sage_context_tests main.cpp test_context_binding.cpp
    test_context_resources.cpp test_jobsystem.cpp test_resources.cpp test_project_saves.cpp)
target_link_libraries(sage_context_tests PRIVATE sage::engine)
add_test(NAME sage_context_tests COMMAND sage_context_tests)
set_tests_properties(sage_context_tests PROPERTIES TIMEOUT 60)
add_subdirectory(lifecycle)
add_subdirectory(extensions)

# ============================================================================
#  crash_probe — программа, которая падает нарочно.
#
#  Обработчик падений нельзя проверить обычным тестом: он по замыслу доводит
#  падение до конца и убивает процесс. Поэтому падение вынесено в отдельный
#  исполняемый файл, а smoke-тест запускает его и проверяет отчёт.
# ============================================================================
add_executable(sage_crash_probe crash_probe.cpp)
target_link_libraries(sage_crash_probe PRIVATE sage::engine)

# ============================================================================
#  exit_probe — программа, которая просто ЗАВЕРШАЕТСЯ (и обязана завершиться
#  чисто).
#
#  Падение при выходе случается ПОСЛЕ main, когда разрушаются статические
#  объекты движка: обычным тестом его не поймать — прогон к тому моменту уже
#  закончен и отчёт напечатан. Поэтому проверка вынесена в отдельный файл, а
#  smoke-тест смотрит КОД ВОЗВРАТА процесса (см. tests/exit_probe.cpp).
# ============================================================================
add_executable(sage_exit_probe exit_probe.cpp)
target_link_libraries(sage_exit_probe PRIVATE sage::engine)

# ============================================================================
#  sage_render_tests — проверка КАРТИНКИ по эталонным кадрам. Требует GL, поэтому
#  собирается по флагу и запускается в CI под xvfb (см. tests/render).
# ============================================================================
option(SAGE_BUILD_RENDER_TESTS "Собрать тесты эталонных кадров (нужен OpenGL)" ON)
if (SAGE_BUILD_RENDER_TESTS)
    add_subdirectory(render)
endif()

# ============================================================================
#  sage_bench — сколько стоят горячие места движка.
#
#  Отдельная программа, а не тест, и это принципиально: тест обязан отвечать
#  «работает/нет», а замер печатает число. Замер, оформленный тестом, начинает
#  падать от загрузки машины сборщика — и ему перестают верить ровно тогда,
#  когда он впервые скажет правду.
# ============================================================================
add_executable(sage_bench
    ${CMAKE_CURRENT_SOURCE_DIR}/../bench/main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../bench/Cases.cpp
)
target_include_directories(sage_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../bench)
target_link_libraries(sage_bench PRIVATE sage::engine nlohmann_json::nlohmann_json)

# Проверка истории не требует сборки движка или графического контекста.
add_executable(sage_editorstate_tests editorstate_main.cpp test_editorstate.cpp
    ../editor/src/EditorHistory.cpp ../editor/src/EditorSelection.cpp)
target_compile_features(sage_editorstate_tests PRIVATE cxx_std_17)
add_test(NAME sage_editorstate_tests COMMAND sage_editorstate_tests)

# Real ImGui popup frames, no editor executable or graphics context required.
add_executable(sage_startup_prompt_tests editorstate_main.cpp test_startup_prompts.cpp)
target_compile_features(sage_startup_prompt_tests PRIVATE cxx_std_17)
target_link_libraries(sage_startup_prompt_tests PRIVATE imgui)
add_test(NAME sage_startup_prompt_tests COMMAND sage_startup_prompt_tests)

# Launcher persistence regression, no graphics context.
add_executable(sage_launcher_tests editorstate_main.cpp test_project_database.cpp
    ../editor/src/ProjectLauncher/ProjectDatabase.cpp)
target_link_libraries(sage_launcher_tests PRIVATE sage::engine nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(sage_launcher_tests PRIVATE shell32)
endif()
add_test(NAME sage_launcher_tests COMMAND sage_launcher_tests)
