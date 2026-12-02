# M00/M01 — итог локальной реализации и проверки

26.11.2026 · Development Build · HEAD `dba27ea892d7e7a46527cf84f9551a03be27f361`.
Ветка `m01-lifecycle`, рабочее дерево содержит пользовательские изменения.
Коммитов, push, PR и решения о Stable нет. Этот протокол дополняет исходный
[read-only M00](audit-baseline.md) и [контракт M01](m01-lifecycle.md).

## Критерии

| Этап / критерий | Доказательство и граница результата |
|---|---|
| M00: SHA, include/SCC, link targets | Исходный snapshot и графы в M00; актуальный [snapshot](benchmarks/m00-m01-completion/source-snapshot.json), [41 File API target](benchmarks/m00-m01-completion/targets.json), [Graphviz](benchmarks/m00-m01-completion/targets.dot). Include guard: 219 exact records, одна известная SCC; baseline не расширен. |
| M00: CI, команды, исходники, владельцы, shutdown, пакеты, editor | Инвентаризация, конкретные path:line, приоритеты и воспроизведения в audit-baseline.md; этот протокол уточняет результаты исполнения. |
| M00: CPU/GPU, память, startup, incremental build | Фактические исходные метрики сохранены в M00. CPU/GPU frame percentiles и first-present **недоступны**: текущий executable не экспортирует покадровую выборку; чистая полная сборка с редактором не измерена. Это ограничения аудита, не успешный performance gate. |
| M01: явные зависимости и меньше legacy lookup | AssetDatabase передаётся ResourceManager; owner cache не маршрутизируется через чужой current. В Application удалён один Instance site upload pump. Default bridge сохранён. |
| M01: последовательные/вложенные контексты и ошибки | Context tests: owner assets, nested/unbound binding, exception unwind, три независимые сессии; exit probe: failed window constructor, partial attach rollback, reverse detach с исключением, повторный Application с тем же контекстом. |
| M01: jobs/streaming до dependent resources | Quiesce до OnDetach; закрытый admission нельзя открыть SetEnabled/Initialize/Dispatch. Настоящая очередь decode отменяется/join до очистки cache; регрессии в context/streaming tests и exit probe. |
| M01: GPU до device | Слои → GPU cache → profiler queries → device → window. Exit probe с OpenGL и включённым profiler; fake-device тест баланса queries в двух сессиях. |
| M01: sanitizer и платформы | Минимальный MinGW sanitizer probe не линкуется: отсутствуют `-lasan`, `-lubsan`. Linux/MSVC/macOS не запускались; одновременные GPU Applications не поддерживаются. |

M00 завершён как аудит с явно отмеченными недоступными измерениями. Реализация
M01a/M01b и проверки его lifecycle-контракта завершены на доступной конфигурации.
**Общая тестовая валидация остаётся красной**; эти результаты не разрешают
объявить релиз готовым. Ошибки ниже не исключались из тестов ради зелёного CI.

## Исправления validation baseline

- `test_scripting.cpp`: явные InputSystem/InputEvent headers восстановили сборку.
- `bench/Cases.cpp`: observable volatile sink сохраняет culling loop в Release;
  Lua benchmark удерживает Scene вместе с ScriptEngine и до замера проверяет
  обновление всех 200 объектов.
- Render font fixtures используют абсолютный source-root path, независимо от cwd.
- Asset-cache test по-прежнему печатает parse/cold/warm/read времена; timing
  assertion заменён проверкой содержимого восстановленного CPU cache. Одиночное
  отношение wall times с GPU upload не является проверкой корректности cache;
  проверки hit/invalidation/corruption и сравнение skeleton/clips сохранены.
- Localization: добавлен отсутствующий перевод и обёртка подписи темы, каталог
  пересобран штатным gen_lang.py. Allowlist не менялся.
- Profiler tests явно закрывают сессию, исключая загрязнение History предыдущим
  тестом. Threaded missing-image regression явно привязывает контекст владельца,
  чтобы проверять missing file, а не ошибку отсутствия контекста.
- Render harness устанавливает штатный crash handler для будущего stack report.

## Фактические проверки

Release `build/audit-m00`, editor OFF, имеющийся dependency cache, Windows 11,
MinGW GCC 14.2, i5-12400F, RTX 3050, 16 GB RAM. SageEditor не собирался.

```powershell
cmake -S . -B build/audit-m00
cmake --build build/audit-m00 --target sage_tests sage_context_tests sage_lifecycle_tests sage_extension_tests sage_scheduler_tests sage_streaming_tests sage_scene_save_tests sage_editorstate_tests sage_opengl_texture_upload_tests sage_opengl_shader_lifetime_tests sage_exit_probe sage_render_tests sage_bench SagePlayer TestGame -j 4
ctest --test-dir build/audit-m00 --output-on-failure --timeout 180
ctest --test-dir build/audit-m00 --output-on-failure --timeout 120 -R '^sage_(tests|context_tests|lifecycle_tests|streaming_tests)$'
```

Все перечисленные targets собраны. После последней правки теста fresh-thread
повторно собран sage_tests и выполнена вторая команда CTest из списка.

| Проверка | Результат |
|---|---|
| Полный CTest | 10/12 suites passed; sage_tests и reference render failed. Полный raw [ctest.log](benchmarks/m00-m01-completion/ctest.log) предшествует последним двум исправлениям test isolation. |
| Последний unit/focused CTest | Context **62/62**, lifecycle **8/8**, streaming **62/62**; общий sage_tests **1587/1612**, 25 failed. [Окончательный лог](benchmarks/m00-m01-completion/ctest-final-focused-and-unit.log), [детали](benchmarks/m00-m01-completion/test-details-final.log). |
| Exit probe, SAGE_PROFILE=1 | exit 0; GPU cube, ошибки ctor/attach/detach, закрытый admission и повторный Application. Injected ERROR-строки ожидаются. [Лог](benchmarks/m00-m01-completion/exit-probe.log). |
| Render properties из корня | exit 0, **558/558**; прежний access violation не повторился. Это не установление причины и не доказательство исправления A11. [Лог](benchmarks/m00-m01-completion/render-properties-root.log). |
| Reference render | 575 assertions passed, одна ошибка lens_flare: mean 0.381, diff pixels 5.79% при допуске 2%. Эталон и допуски не менялись. |
| Все scripts/check_*.py | **12/12 passed**; scanner unittest **9/9**. Команды, cwd, время и exit в [runs.json](benchmarks/m00-m01-completion/runs.json). |
| TestGame 1920×1080 medium, OpenGL, VSync off, cap off, profiler on | 120 кадров, screenshot, exit 0, без ERROR, запуск из каталога игры. [Лог](benchmarks/m00-m01-completion/testgame-1080p-correct-cwd.log). Это smoke, не подтверждение minimum FPS. |

Три новых `sage_bench --runs=3`: median culling 0.429 / 0.651 / 0.458 мс;
Lua 200×200 callbacks 66.992 / 66.082 / 72.017 мс. Это микрозамеры, не frame
time; старые исключённые нулевые строки A10 не используются для сравнения.
Все три процесса exit 0, raw логи рядом с runs.json.

## Остаточные ошибки и ограничения

Полный unit-набор раньше не собирался, поэтому происхождение всех обнаруженных
ошибок относительно исходного снимка **не установлено**. Они не объявляются
регрессиями M01 или заведомо внешними ошибками без отдельного воспроизведения.

- `test_editor_ui_kit.cpp:400`, `test_colorpicker.cpp:280`, `test_ui_stage8.cpp:155`:
  геометрия toolbar, paste undo и style inheritance. Исправление внешнего вида
  или механическое ослабление проверок не выполнялись.
- `test_net.cpp:75` и следующие сценарии: loopback tests failed в sandbox.
  Отдельный запуск того же unit-бинарника вне sandbox с новым cwd/TEMP сократил
  неуспехи до **13/1612**, networking прошёл. Это не делает весь suite зелёным.
- В isolated run остаются save backup, script hot reload, Python process backend,
  UI/style, Cyrillic path и file close/remove ошибки. Полный список и path:line
  сохранены в unit-isolated.log; без удаления проверок.
- `test_animation.cpp:951` использует `/tmp/sage_decode_test.wav`, что непереносимо
  на эту Windows-конфигурацию. Несколько тестов удаляют ещё открытые файлы;
  в логах есть access denied. Это отдельная задача portability tests.
- Повтор полного CTest вне sandbox с прежним системным TEMP дал также segfault
  unit/streaming, file access denied и render timeout 180 с: этот неуспех сохранён,
  а не отброшен. Из него нельзя делать вывод об исправности этих запусков.
- Старую M00 render-пробу повторно запускали под gdb; она не дошла до прежней
  точки за время наблюдения и остановлена. Стек A11 по-прежнему не получен.
- Первый новый TestGame запуск из корня не нашёл относительный
  `assets/models/monument.obj` и был остановлен после fatal startup. Успешный
  smoke выше выполнен из документированного каталога игры.

Локальные подробные build/gdb/isolated/sanitizer логи: `build/m01-evidence/`.
Существенные результаты скопированы в benchmarks/m00-m01-completion.
Не запускались editor selftests/Play-Stop, полный editor CI smoke, другие ОС,
SageCraft/export. Старые исходные метрики M00 сохранены без переименования.

## Производительность: целевая конфигурация

Пользователь задал Intel i5, RTX 3050, 16 GB, 16:9 и **минимум 120 FPS**:
бюджет одного кадра **8.333 мс**. Конкретная модель i5 и число пикселей ещё не
заданы; доступный стенд — i5-12400F, для нового smoke принято 1920×1080.
Исходный baseline M00 остаётся 1280×720 и не сравнивается с 1080p как одна нагрузка.

Следующий performance PR должен экспортировать raw кадры фиксированной сцены,
разделить startup/warmup/steady-state и получить CPU/GPU p50/p95/p99 и худший
кадр. Ни средний FPS, ни успешный 120-frame smoke не доказывают минимум 120 FPS.
Startup/RAM/build budgets пока не заданы. Эти измерения и полная зелёная CI —
вход в release gate M08, а не утверждение Stable на основании данного аудита.

Следующие задачи: отдельный validation-fix для оставшихся воспроизводимых ошибок;
затем M02 с уменьшением существующей SCC. Новые сервисы получают явные
зависимости; оставшиеся Legacy Current/Instance мигрируют по manifest M00.
