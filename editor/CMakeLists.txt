# ============================================================================
#  SageEditor — редактор на ImGui поверх движка. Отдельный исполняемый файл:
#  линкует sage::engine (как и любая игра) плюс imgui (интеграция ImGui держится
#  в редакторе, чтобы движок и игры не тянули imgui без необходимости).
# ============================================================================
# WIN32 — приложение с ОКНОМ, а не консольное. Без этого рядом с редактором
# на Windows вылезает чёрное окно терминала, которое нельзя закрыть отдельно
# от самой программы. Весь вывод и без консоли пишется в sage_editor.log
# рядом с бинарником (см. Log::Init в src/main.cpp).
#
# На Linux/macOS флаг игнорируется, поэтому ветвления здесь не нужно — тот же
# приём, что и у Director 3D (см. Director3D/CMakeLists.txt).
add_executable(SageEditor WIN32
    src/main.cpp
    src/EditorLayer.cpp
    src/EditorLayer_Startup.cpp
    src/EditorLayer_StartupHooks.cpp
    src/EditorLayer_Project.cpp
    src/EditorLayer_Build.cpp
    src/EditorLayer_Prompts.cpp
    src/EditorLayer_ProjectInput.cpp
    src/EditorLayer_Play.cpp
    src/EditorLayer_LuaTests.cpp
    src/EditorPlaySession.cpp
    src/ExternalGame.cpp
    src/EditorRecovery.cpp
    src/EditorLayer_Edit.cpp
    src/EditorSelection.cpp
    src/DragSet.cpp
    src/ConsoleLog.cpp
    src/ProblemGroups.cpp
    src/EditorHistory.cpp
    src/EditorTools.cpp
    src/EditorLayer_Assets.cpp
    src/EditorLayer_Animation.cpp
    src/EditorLayer_Ui.cpp
    src/EditorLayer_Layouts.cpp
    src/EditorLayer_InterfaceDoc.cpp
    src/CursorCapture.cpp
    src/EditorLayer_Panels.cpp
    src/PanelRegistry.cpp
    src/EditorLayer_StatusBar.cpp
    src/selftest/SelfTestE2E.cpp
    src/selftest/UISampleShots.cpp
    src/selftest/PrimitiveShowcase.cpp
    src/selftest/SelfTestFixtures.cpp
    src/selftest/SelfTestFixtureScene.cpp
    src/selftest/SelfTestFrames.cpp
    src/selftest/SelfTestCreateDialog.cpp
    src/selftest/SelfTestInputProbe.cpp
    src/selftest/SelfTestPlugins.cpp
    src/selftest/SelfTestModelHierarchy.cpp
    src/selftest/SelfTestPanels.cpp
    src/selftest/SelfTestGIBake.cpp
    src/selftest/SelfTestAiGraph.cpp
    src/selftest/SelfTestAnimGraph.cpp
    src/selftest/SelfTestAnimWorkspace.cpp
    src/selftest/SelfTestAssetsBrowser.cpp
    src/selftest/SelfTestPivot.cpp
    src/selftest/SelfTestVisualScript.cpp
    src/selftest/SelfTestScenesGone.cpp
    src/selftest/SelfTestPrimitives.cpp
    src/selftest/SelfTestShaders.cpp
    src/selftest/SelfTestAiGraphFrame.cpp
    src/selftest/SelfTestCursorLock.cpp
    src/selftest/SelfTestColliderHandles.cpp
    src/selftest/SelfTestViewportToolbar.cpp
    src/selftest/SelfTestProjectAndAssets.cpp
    src/selftest/SelfTestMaterialsAndEnvironment.cpp
    src/selftest/SelfTestRenderStability.cpp
    src/selftest/SelfTestRun.cpp
    src/selftest/SelfTestSceneAndPlay.cpp
    src/selftest/SelfTestSelection.cpp
    src/selftest/SelfTestSelection_CatalogAndLiveFiles.cpp
    src/selftest/SelfTestSelection_IconsAndDialogs.cpp
    src/selftest/SelfTestSelection_ObjectsAndMarkers.cpp
    src/selftest/SelfTestSelection_SceneBasics.cpp
    src/selftest/SelfTestSystems.cpp
    src/selftest/SelfTestTools.cpp
    src/selftest/SelfTestTools_AssetsAndPanels.cpp
    src/selftest/SelfTestTools_Authoring.cpp
    src/selftest/SelfTestTools_LayoutAndData.cpp
    src/EditorSceneRenderer.cpp
    src/EditorSceneRenderer_Gizmos.cpp
    src/EditorSceneRenderer_Game.cpp
    src/EditorTheme.cpp
    src/PostChainUi.cpp
    src/ParticleUi.cpp
    src/ui/UIStyle.cpp
    src/ui/UI.cpp
    src/ui/ColorPicker.cpp
    src/ui/Commands.cpp
    src/ui/CommandPalette.cpp
    src/EditorIcons.cpp
    src/AssetSlot.cpp
    src/CreateAssetDialog.cpp
    src/NewShader.cpp
    src/ShaderParamsUi.cpp
    src/LogicKinds.cpp
    src/LogicKindsBuiltin.cpp
    src/LuaPlugins.cpp
    src/LuaPlugins_Graph.cpp
    src/LuaPluginsFiles.cpp
    src/PluginsWindow.cpp
    src/ObjectSlot.cpp
    src/GameBuilder.cpp
    src/ScreenColor.cpp
    src/ModelMaterialImport.cpp
    src/ModelHierarchy.cpp
    src/Project.cpp
    src/PluginManager.cpp
    src/ProjectLauncher/ProjectLauncher.cpp
    src/ProjectLauncher/ProjectLauncher_Dialogs.cpp
    src/ProjectLauncher/ProjectDatabase.cpp
    src/ProjectLauncher/ProjectCard.cpp
    src/ProjectLauncher/ProjectThumbnail.cpp
    src/Localization.cpp
    src/panels/ConsolePanel.cpp
    src/panels/ProblemsView.cpp
    src/panels/HierarchyPanel.cpp
    src/panels/InspectorPanel.cpp
    src/panels/InspectorPanel_Material.cpp
    src/panels/InspectorPanel_Entity.cpp
    src/panels/InspectorPanel_Object.cpp
    src/panels/InspectorPanel_Geometry.cpp
    src/panels/InspectorPanel_Passes.cpp
    src/panels/InspectorPanel_Physics.cpp
    src/panels/InspectorPanel_Animation.cpp
    src/panels/InspectorPanel_Effects.cpp
    src/panels/InspectorPanel_RenderTexture.cpp
    src/panels/InspectorPanel_Ai.cpp
    src/panels/InspectorPanel_Script.cpp
    src/animgraph/AnimGraphPanel.cpp
    src/animws/AnimStage.cpp
    src/animws/AnimViewportPanel.cpp
    src/animws/AnimHierarchyPanel.cpp
    src/animws/AnimInspectorPanel.cpp
    src/animgraph/AnimGraphPanel_Canvas.cpp
    src/animgraph/AnimGraphPanel_Sides.cpp
    src/aigraph/AiGraphPanel.cpp
    src/aigraph/AiGraphPanel_Sides.cpp
    src/aigraph/AiGraphPanel_Check.cpp
    src/aigraph/AiGraphCanvas.cpp
    src/aigraph/AiDebugPanel.cpp
    src/aigraph/AiGraphExtensions.cpp
    src/panels/InspectorPanel_AddComponent.cpp
    src/panels/InspectorPanel_Ui.cpp
    src/panels/ViewportPanel.cpp
    src/panels/ViewportPanel_Pilot.cpp
    src/panels/ViewportPanel_Gizmo.cpp
    src/panels/InspectorPanel_Pivot.cpp
    src/panels/GamePanel.cpp
    src/panels/AssetsPanel.cpp
    src/panels/AssetsPanel_Tile.cpp
    src/panels/AssetsPanel_Item.cpp
    src/panels/AssetsPanel_View.cpp
    src/panels/AssetsPanel_Files.cpp
    src/panels/AssetsPanel_Import.cpp
    src/panels/EnvironmentPanel.cpp
    src/panels/GIBakeSection.cpp
    src/EditorPrefs.cpp
    src/HotkeyScope.cpp
    src/PanelWindows.cpp
    src/ObjectCatalog.cpp
    src/RectSelect.cpp
    src/FolderColors.cpp
    src/ViewGizmo.cpp
    src/Progress.cpp
    src/TextureSet.cpp
    src/UIElementProperties.cpp
    src/InterfaceProperties.cpp
    src/UIImageSource.cpp
    src/UIStyleOverride.cpp
    src/InspectorControls.cpp
    src/InspectorControls_Vector.cpp
    src/InspectorControls_Choice.cpp
    src/InspectorControls_Layout.cpp
    src/InspectorFields.cpp
    src/UIElementProperties_Inspector.cpp
    src/UIElementProperties_Layout.cpp
    src/VarsEditor.cpp
    src/SignalLinksEditor.cpp
    src/panels/TopBarPanel.cpp
    src/panels/ViewportTools.cpp
    src/panels/ViewportToolbarRules.cpp
    src/panels/ViewportPanel_Info.cpp
    src/gizmo/Handles.cpp
    src/gizmo/ColliderEdit.cpp
    src/gizmo/ColliderHandles.cpp
    src/gizmo/LightGizmo.cpp
    src/panels/SettingsPanel.cpp
    src/panels/SettingsPanel_Screen.cpp
    src/panels/SettingsPanel_Sections.cpp
    src/panels/settings/SettingsUi.cpp
    src/panels/InputPanel.cpp
    src/panels/InputPanel_Modals.cpp
    src/panels/InputPanel_Properties.cpp
    src/panels/DialogsPanel.cpp
    src/panels/ProfilerPanel.cpp
    src/AssetCovers.cpp
    src/FileBrowser.cpp
    src/PathScope.cpp
    src/Thumbnails.cpp
    src/FsCache.cpp
    src/ModelImportDialog.cpp
    src/CodeEditorApp.cpp
    src/ConfirmDialog.cpp
    src/UICanvas.cpp
    src/UIShapeEditor.cpp
    src/UILayoutOps.cpp
    src/interface/InterfaceClipboard.cpp
    src/interface/InterfaceHierarchyPanel.cpp
    src/interface/InterfaceInspectorPanel.cpp
    src/interface/InterfacePreviewPanel.cpp
    src/interface/InterfaceViewportPanel.cpp
    src/interface/InterfaceWidgets.cpp
    src/ui/TreeLines.cpp
    src/ui/SuggestInput.cpp
    src/panels/AnimationPanel.cpp
    src/panels/AnimationPanel_Timeline.cpp
    src/panels/AnimationPanel_Stage.cpp
    src/panels/AnimationPanel_Curve.cpp
    src/panels/TweenPanel.cpp
    src/TweenUi.cpp
    src/panels/TweenPanel_Cards.cpp
    src/panels/TweenPanel_Menus.cpp
    src/sprite/SpriteEditModel.cpp
    src/sprite/SpritePicker.cpp
    src/sprite/SpriteEditorBinding.cpp
    src/sprite/SpriteEditor.cpp
    src/sprite/SpriteEditor_Canvas.cpp
    src/sprite/SpriteEditor_Inspector.cpp
    src/sprite/SpriteEditor_NineSlice.cpp
    src/panels/settings/BuildSettingsPage.cpp
    src/AssetPreview.cpp
)

# imguizmo — 3D-гизмо во вьюпорте; nlohmann_json — файлы проектов (.sageproj).
target_link_libraries(SageEditor PRIVATE sage::engine imgui imguizmo nlohmann_json::nlohmann_json)
# Пипетка за пределами окна (src/ScreenColor.cpp): на Windows — GDI, на Linux
# libX11 подгружается во время работы (dlopen), поэтому нужна только libdl.
if (WIN32)
    target_link_libraries(SageEditor PRIVATE gdi32 user32)
else()
    target_link_libraries(SageEditor PRIVATE ${CMAKE_DL_LIBS})
endif()
target_include_directories(SageEditor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
# Скелетная модель для САМОПРОВЕРКИ: извлечение клипов анимации проверяется на
# настоящем .glb со скелетом и клипами, а не на синтетике. Путь абсолютный —
# самопроверку запускают из build/editor.
target_compile_definitions(SageEditor PRIVATE
    SAGE_TEST_MODEL="${CMAKE_CURRENT_SOURCE_DIR}/../engine/assets/test_model.glb"
    # Оснастка «как у настоящих персонажей»: жёсткие детали на костях,
    # упакованная карта металличности и шероховатости, свечение, отсечение по
    # альфе (tools/make_test_rig.py).
    SAGE_TEST_RIG="${CMAKE_CURRENT_SOURCE_DIR}/../engine/assets/test_rig.glb"
    # Модель Blockbench в четырёх форматах (tests/data/blockbench_skin) —
    # проверка постановки модели иерархией объектов.
    SAGE_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../tests/data")

# ImGui хранит своё состояние (GImGui) в статической глобальной переменной.
# Плагины (.so) НЕ линкуют libimgui.a сами (см. sage_add_editor_plugin) —
# иначе получили бы СВОЮ копию ImGui с отдельным GImGui и падали бы при
# первом же ImGui::Begin(). Вместо этого их вызовы ImGui:: остаются
# неразрешёнными символами в .so и резолвятся в рантайме (dlopen) против уже
# загруженного ImGui хоста — а для этого хост должен экспортировать свои
# символы (аналог -rdynamic на Linux).
# На Windows недостаточно ENABLE_EXPORTS — DLL плагина не линкуется с
# неразрешёнными символами (в отличие от Linux/.so), поэтому дополнительно
# просим линковщик экспортировать ВСЕ символы SageEditor.exe и сгенерировать
# import-библиотеку (libSageEditor.dll.a), на которую линкуется плагин (см.
# sage_add_editor_plugin в cmake/SageHelpers.cmake). ВАЖНО: CMake-свойство
# WINDOWS_EXPORT_ALL_SYMBOLS применяется только к SHARED-таргетам — для EXE
# оно молча игнорируется (implib получается пустым/не создаётся), поэтому
# флаг линковщика --export-all-symbols передаётся напрямую. На Linux/macOS
# ENABLE_EXPORTS/этот флаг не действуют, там резолвинг ImGui:: символов
# плагина — рантаймовый (dlopen против уже загруженного процесса).
# Манифест с activeCodePage=UTF-8 — см. sage_windows_manifest.
sage_windows_manifest(SageEditor)
# Отладочные таблицы — только в сборке для разработки (см. sage_strip_release).
sage_strip_release(SageEditor)

set_target_properties(SageEditor PROPERTIES ENABLE_EXPORTS ON)
if (WIN32)
    target_link_options(SageEditor PRIVATE -Wl,--export-all-symbols)
endif()

if (MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set(mingw_runtime_script "${SAGE_ENGINE_ROOT}/cmake/windows/StageMinGWRuntime.cmake")
    set_property(TARGET SageEditor APPEND PROPERTY LINK_DEPENDS "${mingw_runtime_script}")
    add_custom_command(TARGET SageEditor POST_BUILD
        COMMAND "${CMAKE_COMMAND}"
                "-DEXECUTABLE=$<TARGET_FILE:SageEditor>"
                "-DCOMPILER=${CMAKE_CXX_COMPILER}"
                "-DOBJDUMP=${CMAKE_OBJDUMP}"
                -P "${mingw_runtime_script}"
        COMMENT "Staging MinGW runtime DLLs next to SageEditor"
        VERBATIM)

    if (SAGE_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
        add_test(NAME sage_editor_mingw_startup
            COMMAND "${CMAKE_COMMAND}"
                    "-DEDITOR=$<TARGET_FILE:SageEditor>"
                    "-DWORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/mingw-startup"
                    -P "${SAGE_ENGINE_ROOT}/tests/cmake/EditorMinGWStartup.cmake")
        set_tests_properties(sage_editor_mingw_startup PROPERTIES TIMEOUT 45)
    endif()
endif()

# Ассеты редактора (его шейдеры превью) — рядом с бинарником.
add_custom_command(TARGET SageEditor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/assets $<TARGET_FILE_DIR:SageEditor>/assets
    COMMENT "Копирование ассетов редактора рядом с бинарником")

# ШРИФТ ДВИЖКА — РЯДОМ С РЕДАКТОРОМ, как он кладётся рядом с любой игрой
# (см. sage_add_game в cmake/SageHelpers.cmake). Редактор рисует интерфейс
# ИГРЫ тем же UIRenderer, и без своего шрифта тот уходил к системным: на
# Linux находился DejaVu, а на Windows дело доходило до C:/Windows/Fonts, где
# чужой шрифт роняет запекание атласа. Идёт ПОСЛЕ копирования ассетов
# редактора: тот каталог копируется целиком.
add_custom_command(TARGET SageEditor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:SageEditor>/assets/fonts
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/../engine/assets/fonts/sage-default.ttf
            $<TARGET_FILE_DIR:SageEditor>/assets/fonts/sage-default.ttf
    COMMENT "Копирование шрифта движка рядом с редактором")

# ТЕМЫ ОФОРМЛЕНИЯ — рядом с бинарником, в themes/. Читаются при запуске, а не
# вкомпилированы: добавить своё оформление можно, ничего не собирая (см.
# editor/themes/README.txt и EditorTheme.h).
add_custom_command(TARGET SageEditor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/themes $<TARGET_FILE_DIR:SageEditor>/themes
    COMMENT "Копирование тем оформления рядом с бинарником")

# ВСТРОЕННЫЕ ПЛАГИНЫ НА LUA — папками в plugins/ рядом с бинарником (там же,
# где нативные .so/.dll). Сборка их не трогает: это текст, редактор читает его
# при запуске (src/LuaPlugins.h).
add_custom_command(TARGET SageEditor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/plugins/lua $<TARGET_FILE_DIR:SageEditor>/plugins
    COMMENT "Копирование встроенных плагинов на Lua рядом с бинарником")

# Плагины редактора (см. src/PluginAPI.h) — каждый sage_add_editor_plugin()
# ниже собирается отдельной динамической библиотекой и копируется в plugins/
# рядом с SageEditor; должны идти ПОСЛЕ add_executable(SageEditor) выше — их
# POST_BUILD команда ссылается на $<TARGET_FILE_DIR:SageEditor>.
add_subdirectory(plugins/example_stats)
