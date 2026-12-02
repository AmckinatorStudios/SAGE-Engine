# M00 — аудит рабочего дерева SAGE Engine

Дата: 26.11.2026. Канал: **Development Build**, версия определяется `VERSION`.
Статус M00: **Готов** как аудит; недоступные измерения отмечены явно.
Ниже сохранён исходный read-only снимок. Последующие исправления и результаты,
включая неуспешные проверки, — в [итоговом протоколе M00/M01](m00-m01-validation.md).
Полная валидация не зелёная; это не release gate.

## Идентичность и границы

- Исходный HEAD: `dba27ea892d7e7a46527cf84f9551a03be27f361`.
- Исходная ветка: `claude/phase1-scripting-migration`, ветка отчёта: `audit/m00-baseline`.
- Аудируется рабочее дерево, включая существующие tracked/untracked изменения,
  а не чистый HEAD и не SHA `45b705e3f1e8c976da9f5578dc703867c0b4ae68` старого обзора.
- [Хеши файлов исходного снимка](benchmarks/m00-2026-11-26/source-snapshot.json)
  позволяют проверить принадлежность результата исходникам. Полный diff оставлен
  локально в `build/audit-m00/artifacts/working-tree.patch`; он не включён в отчёт.
- `CLAUDE.md` и `.claude/rules` удалены пользователем; исторические инструкции
  прочитаны как контекст, файлы не восстановлены. Действуют AGENTS.md и запрос M00.
- Изменения этого аудита ограничены документацией и артефактами доказательств.
  Код, форматы, API, allowlist и baseline не исправляются.
- `git submodule status` не сработал: Git/MSYS завершился с кодом 66
  (`NtCreateDirectoryObject ... 0xC0000022`). Полная идентификация зависимостей
  требует отдельной проверки; сборка использует имеющийся локальный dependency cache.

## Графы и фактические зависимости

[Граф CMake](benchmarks/m00-2026-11-26/targets.dot),
[File API targets](benchmarks/m00-2026-11-26/targets.json),
[include edges](benchmarks/m00-2026-11-26/include-edges.json),
[граф модулей](benchmarks/m00-2026-11-26/modules.dot),
[сводка](benchmarks/m00-2026-11-26/graph-summary.json).

Include-анализ использует `scan()` текущего `scripts/check_layers.py`, включая
разрешение forwarding headers. Это лексический граф всех веток `#if`, только
разрешённых внутренних includes; внешние библиотеки и внутримодульные includes
не входят в счёт межмодульных рёбер. При вызове `scan()` локальные `includes` и
`graph` сохранены через Python tracing без изменения скрипта.

Получены **859 межмодульных include occurrences, 90 направленных module edges**.
Одна нетривиальная SCC: `anim, audio, ecs, gi, net, render, scene, ui`.
Точный baseline v2 содержит **219 записей долга**. Запись включает причину и
пару source/header; одно включение может иметь несколько причин. Это не число
уникальных циклов и не сопоставимый напрямую старый агрегат 63.

В выбранной CMake-конфигурации **нет нетривиальных target SCC**. Это не означает
независимость world/core: основные подсистемы всё ещё собраны одним STATIC target.
File API не представляет header-only INTERFACE targets как отдельные build targets;
область видимости дополнительно проверена по CMake-исходникам.

| Контракт | Фактическое состояние | Доказательство |
|---|---|---|
| Агрегат | `sage_engine STATIC`, `sage::engine ALIAS` | `engine/CMakeLists.txt:326` |
| PUBLIC | glfw, glad, glm, sol2, stb, EnTT, nlohmann_json; платформенные библиотеки | `engine/CMakeLists.txt:363`, `:419` |
| PRIVATE | tinyobjloader, tinygltf, miniaudio, miniz; условно Jolt и Vulkan dependencies | `engine/CMakeLists.txt:374`, `:388`, `:410` |
| Lua | sol2 INTERFACE транзитивно требует lua54 | `CMakeLists.txt:247` |
| Runtime | В замыкании SagePlayer нет imgui/ImGuizmo/editor | `targets.json`, target SagePlayer |
| Тесты | `sage_tests` требует imgui и imguizmo | `tests/CMakeLists.txt:192` |
| RHI | OpenGL исходники входят в engine; Vulkan добавляется при наличии volk | `engine/CMakeLists.txt:392–412` |

PRIVATE-зависимости статического архива могут оставаться обязательными на конечном
link step; PRIVATE не доказывает возможность исключить подсистему из поставки.
Граф построен с editor OFF, editor UI ON для существующего общего набора тестов,
Vulkan/Jolt ON. Editor targets в этом графе отсутствуют намеренно. Дополнительно выполнен
**configure без сборки** с editor ON:
[полный граф](benchmarks/m00-2026-11-26/targets-editor.dot),
[File API](benchmarks/m00-2026-11-26/targets-editor.json): 42 targets,
нет нетривиальных target SCC. SageEditor при этом не компилировался.

## Реестр выводов

| ID | Приоритет / статус | Доказательство и риск | Воспроизводимая проверка / следующий шаг |
|---|---|---|---|
| A01 | P0, подтверждено с новой метрикой | Одна SCC из восьми модулей; точные edges сохранены. Например `Scene.h:14` включает UI, `:16` reflection, `RenderPipeline.h:54` хранит Scene*. | `python scripts/check_layers.py`; разбирать конкретные edges, не менять правило слоёв ради нуля. |
| A02 | P1, подтверждено | `engine/CMakeLists.txt:326`: единый STATIC; ацикличный CMake-граф скрывает внутреннюю связность. | После M02 выделять core/world/assets/RHI; проверить внешнего consumer и отсутствие GPU/UI в headless link closure. |
| A03 | P0, частично устарело | `EngineContext.h:109`: **thread_local**, а не process-wide current. Сервисы owned, device borrowed (`:75`, `:99`). Legacy bridge сохраняется. | Уже существуют `test_context_binding.cpp:8,28`; M01 должен сокращать оставшиеся зависимости, не создавать новый locator. |
| A04 | P1, подтверждено | `EditorLayer.h`: 945 строк; включает scene/render/scripts/physics/audio, владеет scene, renderer, history, selection, plugins (`:708`, `:710`, `:748`, `:775`, `:944`). | Сужать host по одному сценарию; сохранить Play/Stop, recovery и транзакции. |
| A05 | P1, подтверждено | `scene/Components.h:30–44`: зонтик нескольких подсистем. `Scene.h` содержит render/UI contracts и convenience API. | Сохранить внешний compatibility umbrella, уменьшать внутренние includes вместе с тестами round-trip/ref remap. |
| A06 | P1, подтверждено | `editor/src/PluginAPI.h:20–37`: C++ virtual API, `OnImGui`; бинарный контракт зависит от хоста/toolchain. | Native v1 сохранить; C ABI вводить только при подтверждённой потребности независимой поставки. |
| A11 | P0 investigation, render validation не зелёная | CTest render: 573 assertions passed / 3 failed; properties из artifacts: 556 / 2. Запуск properties из корня завершился `0xC0000005` после Pipeline checks. Стек и причина пока не установлены. | Сохранён `render-properties-root.log`; отдельное воспроизведение/stack trace перед выводом о дефекте подсистемы. Lens reference mismatch не приравнивается к доказанному дефекту GPU backend. |
| A10 | P1, benchmark validity | `bench/Cases.cpp:134–141`: culling result consumed only under impossible `visible < 0`; Release prints 0.000 ms. `:233` captures only ScriptEngine, not its scene, which leaves scope after registration. | Culling/script rows excluded from performance baseline pending an observable sink and explicit scene lifetime/side-effect checks. No speedup claim from these numbers. |
| A09 | P1, воспроизведён build blocker | `tests/test_scripting.cpp:695`: неполный InputSystem; далее отсутствуют InputEvent/Key/ActionSettings. Общий sage_tests не собран. | Release build sage_tests завершился ошибкой; отдельный prerequisite PR с явными includes и полным повторным unit run. |
| A08 | P1, подтверждён пробел контракта ZIP | `assets/Zip.cpp:61–115`: имя проверяется лексически, затем запись извлекается; лимитов числа записей/суммарного output в API нет. Проверка существующих symlink/junction родителей не видна. Это отличается от bounded PackReader. | Отдельный M04 PR: budgets и containment tests; эксплуатация через symlink в M00 не воспроизводилась. |
| A07 | P1, обнаружено проверкой | Localization guard сообщает 9 замечаний: raw label, отсутствующий перевод, 7 отсутствующих generated entries. | `PYTHONIOENCODING=utf-8 python scripts/check_localization.py`; отдельный небольшой PR, аудит их не исправляет. |

Полные списки кандидатов на legacy-вызовы:
[engine](benchmarks/m00-2026-11-26/engine-legacy-calls.json),
[editor](benchmarks/m00-2026-11-26/editor-legacy-calls.json),
[runtime](benchmarks/m00-2026-11-26/runtime-legacy-calls.json).
Поиск `::Current/CurrentOrNull/Instance/Get(` дал 274/266/15 строк соответственно.
Это **кандидаты**, включая обычные Get, комментарии и объявления; эти числа нельзя
выдавать за число ServiceLocator call sites. Для конкретного PR сравнивать точные
вызовы выбранного сервиса, а не общий regex-счётчик.

## Владение, кадр и расширения

```mermaid
flowchart TD
    A[Application] --> D[GraphicsDevice]
    A --> W[Window / GL context]
    A --> L[Layer stack]
    A --> C[EngineContext: owned or borrowed]
    C --> J[JobSystem]
    C --> R[ResourceManager / AssetDatabase]
    C --> O[Config / importers / GPU registries]
    C -. borrowed device .-> D
    B[EngineContextBinding] -. thread binding .-> C
```

`Application.cpp:148–195`: bind context → shutdown jobs → disable lazy pool →
reverse OnDetach с перехватом исключений → clear layers → release GPU caches →
обнулить borrowed/current device → destroy device → destroy window. Это
подтверждённый порядок исходников, не доказательство отсутствия любых утечек.
`EngineContext.cpp:35–65` повторно привязывает себя на teardown, останавливает jobs,
освобождает GPU caches и явно сбрасывает сервисы. Частичная инициализация и ошибки
worker creation имеют существующие тесты; одновременные GPU Applications не обещаются.

`Application.cpp:276–358`: pump uploads на главном потоке → OnUpdate слоёв →
OnRender → SwapBuffers → PollEvents → EndFrame → ограничение FPS. При iconified
окне отрисовка пропускается. SystemScheduler — отдельный используемый composition
механизм; `SystemScheduler.cpp:74–85` обходит снимок shared descriptors, что
сохраняет callbacks текущего запуска при Add/Remove/Clear.

`ComponentRegistry.cpp:29–35` содержит process-global registry; снимки удерживают
описатели callbacks. `ComponentRegistry.h:99` явно предупреждает, что Unregister
не является unload barrier. Тест настоящего unload уже есть:
`tests/extensions/main.cpp:46`. Новый параллельный реестр не нужен.
`ScriptRuntime.h:11–12` уже использует LanguageBackend и включает Scene.h;
языковую абстракцию повторно вводить нельзя.

`assets/Pack.cpp:419–512`: чтение проверяет counts, index/stored/output/total
budgets; `:598–630` VFS хранит global mount. Runtime монтирует пакет в
`PlayerLayer.cpp:128`, читает project/index, затем загружает сцену (`:267`).
Наличие global mount ограничивает предположение об изоляции нескольких проектов
в процессе; это не установленная гонка без конкурентного воспроизведения.
`TextureStreamer.cpp:53–83,110–187` использует конечные слоты, лимиты и join worker.

## Редактор и непроверенные риски

- EditorHost уже отделяет панели от конкретного EditorLayer, но возвращает mutable
  Scene, GameObject и службы (`EditorHost.h:16–29`, `EditorLayer.h:126–130`).
  Это частичная декомпозиция, не готовый frontend без указателей на engine objects.
- EditorHistory уже самостоятельный класс: ограниченные snapshots, pending
  транзакция и сохранение истории при неуспешном restore (`EditorHistory.cpp:10–106`).
  EditorPlaySession уже владеет Play runtime и исходным snapshot (`:27–47`).
  M05 расширяет их тестируемые границы, не заменяет их дубликатами.
- UIStyle содержит layout tokens, EditorTheme — роли/цвета и применение темы;
  UI kit использует оба. Это разделение ответственности само по себе не является
  дублированием состояния. Оформление и Dear ImGui остаются прежними.
- ViewportPanel использует EditorHost, ImGuizmo и engine components; renderer уже
  вынесен в EditorSceneRenderer. `EditorSceneRenderer.cpp:774,791` выполняет RGB
  readback для чтения viewport/game images. Наличие readback подтверждено,
  постоянная блокировка main thread или вызов на каждом кадре не установлены.
- PluginManager (`:148–190`) удаляет запись до unload callback, вызывает destroy,
  затем закрывает библиотеку; при exception destroy оставляет модуль загруженным.
  Это защитный контракт, а не доказанная утечка обычного shutdown.
- Проверки произвольных импортёров, symlinks, Lua-плагинов, сторонних callbacks,
  аварийного shutdown, GPU lifetime и гонок не исчерпываются чтением этих файлов.
  Конкретный пробел ZIP выделен отдельно как A08; `LuaPluginsFiles.cpp:128`
  использует этот extractor при установке плагина.
  Для каждого расширенного вывода нужен отдельный test/repro. Lua-плагины пока
  считать доверенным локальным кодом; подтверждённого sandbox в M00 нет.

## CI и воспроизведение

- `ci.yml`: Ubuntu 24.04, статические guards; configure Release с
  `SAGE_BUILD_UPLOAD_BENCHMARK=ON`, сборка, API hints check, CTest без основного
  render suite, OpenGL под xvfb, затем `scripts/ci_smoke_test.sh`. Отдельный
  MinGW cross-build проверяет компиляцию Windows, не запуск Windows binaries.
- `windows.yml`, `linux.yml`, `macos.yml`: отдельные packaging/build workflows;
  наличие workflow не подтверждает их успешное исполнение на этом снимке.
- `render-gpu.yml`: реальный GPU runner при заданной `SAGE_GPU_RUNNER`,
  `sage_render_tests --properties --references tests/render/references`;
  отсутствие runner явно пропускает проверку.
- Linux/macOS CI, sanitizer matrix, packaging и внешний SageCraft здесь
  не исполнены. Старые замеры `docs/benchmarks` не переименованы в результаты M00.

## Выполнение проверок и performance

Окружение: Windows 11 build 26200, Intel i5-12400F / 12 logical CPUs,
17 032 908 800 bytes физической RAM, RTX 3050; фактический контекст OpenGL 3.3,
NVIDIA 610.88. MinGW GCC 14.2.0, CMake 3.31.5, Ninja 1.12.1, Python 3.13.2.
[Environment](benchmarks/m00-2026-11-26/environment.json).
CIM оказался недоступен; CPU/GPU/память получены через registry, Win32 API и GL log.

### Команды и результаты

```powershell
# Внешние зависимости берутся из существующего локального cache.
cmake -S . -B build/audit-m00 -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DSAGE_BUILD_EDITOR=OFF -DSAGE_BUILD_TESTS=ON -DSAGE_BUILD_RUNTIME=ON `
  -DSAGE_BUILD_EDITOR_UI=ON -DFETCHCONTENT_FULLY_DISCONNECTED=ON `
  -DFETCHCONTENT_BASE_DIR="$pwd/build/_deps" `
  --graphviz=build/audit-m00/artifacts/targets.dot
cmake --build build/audit-m00 --target sage_lifecycle_tests sage_tests sage_bench sage_exit_probe SagePlayer sage_render_tests -j 4
# После ошибки sage_tests — независимые цели, без исправления/подавления ошибки:
cmake --build build/audit-m00 --target sage_lifecycle_tests sage_bench sage_exit_probe SagePlayer sage_render_tests sage_extension_tests sage_scheduler_tests sage_streaming_tests sage_scene_save_tests sage_editorstate_tests sage_opengl_texture_upload_tests sage_opengl_shader_lifetime_tests TestGame -j 4
ctest --test-dir build/audit-m00 --output-on-failure --timeout 180
python -X utf8 -m unittest discover -s scripts/tests -v
```

Перед configure созданы File API query `codemodel-v2` в соответствующих binary
каталогах. Граф editor ON получен отдельным configure в
`build/audit-m00-editor-graph` с тем же cache; сборка редактора не запускалась.
Cache содержит также third-party binary directories, переконфигурированные в
Release; это не полностью холодная сборка с загрузкой зависимостей.

| Проверка | Результат |
|---|---|
| Все 12 `scripts/check_*.py` | 11 exit 0; localization exit 1, 9 замечаний |
| Python unittest `scripts/tests` | 9 tests passed |
| Начальная Release-сборка | Ошибка `test_scripting.cpp`; последний завершённый Ninja edge на 576,038 с, **не успешный clean build time** |
| Независимые Release targets из второй команды | Все собраны |
| CTest | Exit 8, 25,70 с: 9 suites passed, sage_tests Not Run, sage_render_tests Failed |
| editorstate / lifecycle / extensions / scheduler | 25 / 8 / 19 / 6 внутренних тестов passed |
| streaming / scene save / interruption | 61 / 22 tests passed; interruption suite passed |
| OpenGL texture upload / shader lifetime | Обе suites passed; shader lifetime 4 внутренних теста |
| Render из CTest working directory | 573 assertions passed, 3 failed: lens_flare reference, cache timing, custom font |
| Render `--properties` из artifacts | 556 assertions passed, 2 failed: cache timing, custom font |
| Render `--properties` из корня | Custom font прошёл; cache timing failed; затем access violation `0xC0000005`, итогового PASS нет |
| Exit probe | Exit 0; ERROR-строки соответствуют намеренным отказам окна и OnDetach в этой probe |
| `sage_bench` | Три запуска exit 0; culling/script исключены из baseline (A10) |
| TestGame | Пять startup runs по 120 кадров exit 0; отдельный smoke 1800 кадров / cap 60 exit 0, round-trip PASS, pickups и portal room2, без ERROR |
| SagePlayer | Текущий бинарник запустил копию прежнего selftest_project, 10 кадров, screenshot, exit 0, без ERROR; это не новый экспорт редактором |

Первый запуск Python guards падал при печати кириллицы в cp1252. Финальные
результаты получены с `PYTHONIOENCODING=utf-8`, исходники guards не менялись.
Рендерные ошибки не скрывались переснятием эталонов. Font failure зависит от
working directory: `Checks_UI.cpp:325` читает относительный `engine/assets/...`.
`Checks_Scene.cpp:571` требует warmMs < parseMs; нарушение этого timing assertion
само по себе не доказывает ошибку содержимого кэша. Root-run crash — отдельный
незакрытый результат, а не объяснение этих assertions. Попытка получить стек
через `gdb --batch` остановлена timeout 120 с до достижения прежней точки
падения; стек не получен. Это не успешное повторное воспроизведение.

### Фактические метрики

[Raw запусков](benchmarks/m00-2026-11-26/runs.json),
[сводка метрик](benchmarks/m00-2026-11-26/metrics.json),
[CPU benchmark](benchmarks/m00-2026-11-26/bench-summary.json).
Внешний sampler опрашивает Win32 process memory примерно каждые 10 мс;
публикуются максимумы **выборки**, не гарантированный абсолютный peak.

| Метрика / сценарий | Результат | Ограничение |
|---|---|---|
| Startup до `TESTGAME: started` | 0,686 / 0,513 / 0,488 / 0,475 / 0,489 с; медиана 0,489 с | Не first-present; OS/driver caches не очищались, погрешность опроса около 10 мс |
| Working set / private bytes, первый 120-frame run | 344,0 / 382,4 MiB | Этот процесс выполнялся 15,12 с; последующие — около 0,85–0,89 с; прогрев неодинаков |
| Working set / private bytes, 1800-frame smoke | 138,3 / 224,3 MiB | Прогретый запуск 29,825 с; Windows working set не называется Linux RSS |
| Incremental Log.cpp → sage_bench | 4,411 / 4,615 / 4,614 / 4,634 / 4,736 с; медиана 4,615 с | 1 TU + archive + executable link, -j4; timestamp восстановлен, байты исходника не менялись |
| Flat world matrices, 20k | 2,022 мс | Медиана трёх опубликованных benchmark medians |
| Hierarchy matrices, 10k depth 20 | 1,328 мс | Тот же метод |
| Physics 300 boxes × 60 steps | 23,370 мс | Тело микрозамера, не полный кадр |
| UI 240 elements × 200 | 12,935 мс | Тело микрозамера |
| Save / load 2000 objects | 19,450 / 19,782 мс | Тело микрозамера |
| CPU/GPU frame p50/p95/p99 | Недоступны | Профилировщик хранит frame/30-frame averages, но текущий executable не экспортирует raw кадры |
| Startup до первого present | Недоступен | Маркер started предшествует части lazy shader compilation |
| Успешный clean full build time | Недоступен | Общая unit-сборка остановилась; редактор не собирался |

Настройки TestGame: OpenGL, 1280×720, medium, VSync off, room1 по умолчанию,
без N×N stress и внешнего PBR override; исходные игровые файлы зафиксированы
manifest. Произвольный seed не добавлялся: в исходниках TestGame нет RNG/seed
настройки. Startup runs завершаются на кадре 120; smoke — на 1800, cap 60.
Они не заменяют запланированные три steady-state прогона 10+60 секунд: raw frame
export отсутствует. Для него нужна отдельная задача инструментирования, затем
повторный замер на той же сцене и согласованном слабом ПК.

Сумма времён микрозамеров не считается frame time. Culling 0.000 мс и Lua
0.005 мс не публикуются как показатели производительности движка. Budgets пока
не заданы; эти числа не устанавливают пригодность для слабых ПК или Stable.

Не запускались: сборка/selftests SageEditor и Play/Stop текущего снимка,
полный `ci_smoke_test.sh` (требует editor), Linux/macOS и Windows cross CI,
ASan/UBSan, Vulkan benchmark, внешний SageCraft, новый export/package и лицензии.
Они перечислены как ограничения, а не успешные проверки.

## Очередь PR после baseline

1. **M00 / этот PR:** документация, исходный manifest, графы, фактические результаты
   и ограничения. Не смешивать существующий большой diff с audit-only PR:
   предварительно сохранить пользовательскую работу отдельной согласованной серией.
2. **Отдельный validation-fix:** восстановить компиляцию `test_scripting.cpp`
   явными заголовками необходимых input типов и прогнать весь `sage_tests`.
   Затем устранить 9 замечаний локализации; generated каталог обновляется
   штатным инструментом, затем повторяется guard. Не расширять allowlist.
3. **M01a:** constructor injection для одного ограниченного среза — служба upload
   pump в Application вместо `ResourceManager::Instance()` (`Application.cpp:279`).
   Контракт: используется ResourceManager именно `m_context`; bridge сохраняется.
   Проверки: binding exception/nesting, owner context jobs, exit probe; без обещания
   поддержки одновременных GPU Applications. Следующие сервисы выбирать по manifest.
4. **M02:** отдельные PR на Scene/UI contracts и render extraction, используя
   текущие ComponentRegistry/LanguageBackend; каждый PR уменьшает exact edges,
   сохраняет unknown JSON, clone и ref remap. Target gate 0 до выпуска остаётся.
5. **M03:** после реального уменьшения SCC выделять targets; headless проверяется
   link closure, а не только editor OFF. Сохранить sage::engine и consumer fixture.
6. **M04/M05:** закрывать конкретные gaps импортёров/registration lifetime и editor
   commands; сохранять существующие bounded streaming и snapshot contracts.
7. **M08:** отдельное согласование budgets, платформ, clean full build и editor
   lifecycle, реальный export/run и внешний проект. Stable требует решения о релизе.

Перед M01 отдельно исследовать A11 (root-run access violation), восстановить
общую unit-сборку A09 и достоверность benchmark A10. Эти проблемы не скрываются
архитектурной миграцией.

M01 начинается после согласования этого baseline. Непроверенные платформы и
отсутствующие frame samples не превращаются в успешный release gate.
