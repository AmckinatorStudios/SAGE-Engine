# ============================================================================
#  sage_render_tests — проверка КАРТИНКИ по эталонным кадрам.
#
#  Отдельная цель, а не часть sage_tests: здесь нужен графический контекст, а
#  обычные тесты движка сознательно работают без него (и потому гоняются везде).
#  В CI запускается под xvfb; локально — только если явно попросили, потому что
#  на другой видеокарте эталоны могут разойтись в пределах точности драйвера
#  (подробности — в RenderTestHarness.h).
# ============================================================================
add_executable(sage_render_tests
    main.cpp                 # только порядок прогона
    Fixture.cpp              # общая оснастка: сцена, камера, проход, учёт
    Checks_Frame.cpp         # кадр и пост-обработка
    Checks_Particles.cpp     # частицы
    Checks_Animation.cpp     # морфинг и обратная кинематика
    Checks_Reflections.cpp   # отражения и блик
    Checks_Shadows.cpp       # тени
    Checks_ShadowQuality.cpp # качество теней солнца: отрыв, рябь, зерно, стабильность
    Checks_Scene.cpp         # детализация, отсечение, кэш, небо, RHI
    Checks_Materials.cpp     # материал: от файла до пикселей
    Checks_UI.cpp            # интерфейс: части не наезжают и не красят друг друга
    Checks_UIPixels.cpp      # интерфейс по пикселям: края, градиент, шрифт-картинка
    Checks_UIControls.cpp    # выключатель, вертикальный ползунок, список
    Checks_UIShape.cpp       # формы: круг, эллипс, градиент, обводка
    Checks_Volumetrics.cpp   # объёмный свет: зерно, полосы, кайма
    Checks_Stability.cpp     # дрейф, утечки, разрешения, смена размера
    Checks_Textures.cpp      # мипмапы, детализация, анизотропия
    Checks_Display.cpp       # режим экрана: проба и откат
    Checks_Pipeline.cpp      # свой рендер: вычисления, граф, шейдеры
    Checks_CameraPasses.cpp  # проходы камеры
    Checks_MaterialBlend.cpp # смешение материала
    Checks_Screenshot.cpp    # снимок экрана
    Checks_ImageEffects.cpp  # эффекты изображения
    Checks_Lens.cpp          # хроматическая аберрация
    RenderTestHarness.cpp    # сравнение картинок и запись эталонов
)

target_include_directories(sage_render_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/..   # общая оснастка тестов (GltfSparseModel.h)
    ${SAGE_ENGINE_ROOT}/external/stb
)
target_link_libraries(sage_render_tests PRIVATE sage::engine glfw)

# Эталоны лежат рядом с исходниками и коммитятся: их diff в ревью — это и есть
# «картинка изменилась вот так».
target_compile_definitions(sage_render_tests PRIVATE
    SAGE_RENDER_REFERENCES="${CMAKE_CURRENT_SOURCE_DIR}/references"
    # Тестовая модель: сгенерирована tools/make_test_model.py и закоммичена.
    # Путь абсолютный, потому что тест запускают из разных каталогов.
    SAGE_TEST_MODEL="${SAGE_ENGINE_ROOT}/engine/assets/test_model.glb"
    # Проверочная оснастка: жёсткие детали на костях, упакованная карта
    # metallic-roughness, свечение, отсечение по альфе (tools/make_test_rig.py).
    SAGE_TEST_RIG="${SAGE_ENGINE_ROOT}/engine/assets/test_rig.glb")
target_compile_definitions(sage_render_tests PRIVATE SAGE_TEST_ROOT="${SAGE_ENGINE_ROOT}")

add_test(NAME sage_render_tests
         COMMAND sage_render_tests --references ${CMAKE_CURRENT_SOURCE_DIR}/references)
add_test(NAME sage_render_tests_no_instancing
         COMMAND sage_render_tests --references ${CMAKE_CURRENT_SOURCE_DIR}/references --no-instancing)

add_executable(sage_opengl_texture_upload_tests TextureUpload.cpp)
target_link_libraries(sage_opengl_texture_upload_tests PRIVATE sage::engine glfw glad)
add_test(NAME sage_render_tests_texture_upload COMMAND sage_opengl_texture_upload_tests)

add_executable(sage_opengl_shader_lifetime_tests ShaderLifetime.cpp)
target_include_directories(sage_opengl_shader_lifetime_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(sage_opengl_shader_lifetime_tests PRIVATE sage::engine glfw glad)
add_test(NAME sage_render_tests_shader_lifetime COMMAND sage_opengl_shader_lifetime_tests)
set_tests_properties(sage_render_tests_shader_lifetime PROPERTIES TIMEOUT 60)
