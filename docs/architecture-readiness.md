# Оценка основы SAGE Engine после этапов 1–5

Дата: 25 ноября 2026. Версия в репозитории: 0.5.0.
Оценка относится к текущему рабочему дереву, включая изменения предыдущих
этапов. Это целевой обзор архитектуры и проверенных контрактов, не аудит
каждой функции, безопасности всех форматов или всех игровых возможностей.

## Вердикт

**Основу можно использовать и развивать дальше. Переписывать движок с нуля
оснований нет. Но считать фундамент полностью стабилизированным для production
и неограниченного расширения пока рано.**

Для разработки игр, редактора и новых систем в существующей модели — один
Application, последовательная игровая логика, основной OpenGL backend — есть
содержательная рабочая база: явный владелец сервисов, стадии кадра, ECS,
сериализация и расширяемые компоненты, отдельные consumer/editor/runtime,
проверяемые границы RHI и модулей. Изменения отказов и teardown уже имеют
регрессионную защиту. Это существенно больше набора несвязанных прототипов.

Контракты мутации scheduler и bounded streaming ниже реализованы и имеют регрессионные проверки. Одновременные GPU-приложения, независимые загружаемые подсистемы,
стабильный бинарный SDK и production Vulkan из имеющейся основы автоматически
не следуют. Для них потребуются отдельные контракты и работа.

## Структура и что уже хорошо

Снимок исходников: 653 C/C++ header/source/inl файла в `engine/src`, около
140 тысяч строк с комментариями; 19 каталогов модулей `sage`. В `editor/src` —
356 файлов, в `tests` — 178. Это показатели масштаба, не оценка качества и не
число тестов. Внешние зависимости и generated/build-файлы не включены.

- **Сборка приложения отделена от основы.** `app` собирает сервисы;
  `core`/`rhi` не включают верхние подсистемы. Внешняя программа собирается через
  `sage::engine`; проверяется сохранение настроек родительского CMake и
  локальность generated-файлов. Это реальная пригодность к встраиванию.
- **Владение стало явным.** `EngineContext` владеет сервисами; привязка к потоку
  — отдельный RAII-объект. `Application` останавливает jobs перед detach и
  освобождает GPU-кэш до устройства. Это правильное направление, совместимое
  с дальнейшим dependency injection, без обязательной массовой миграции API.
- **Расширение компонентов действительно проходит общий путь.** Реестр типов
  участвует в save/load/copy/ref remap; неизвестный JSON сохраняется. Native
  extension suite проверяет фактический unload/reload модуля и освобождение
  snapshots до unload, а не только удаление записи из map.
- **Границы удерживаются автоматикой.** Проверяется RHI, направления include,
  SCC и точные старые зависимости. Новый include не прячется за прежним счётом.
  Это делает архитектурный долг наблюдаемым, хотя не устраняет его.
- **Есть измеримая оптимизация с сохранённым контрактом.** В этапе 5 уменьшено
  число синхронных отправок на sampled texture с двух до одной; staging живёт
  до завершения GPU. Есть raw benchmark и readback всех проверяемых subresources,
  fault injection submit и проверка остаточных VMA allocations.

## Незакрытые проблемы по приоритету

### Закрыто: мутация scheduler из callback

`SystemScheduler::Run` удерживает снимок shared descriptors. Add/Remove/Clear
сразу меняют состав следующего запуска; текущий кадр исполняет прежний список
целиком, сохраняя callbacks и их захваты до конца обхода. Count/Order показывают
следующий состав. Успешные изменения сохраняются при исключении callback;
остальные системы продолжают работу. LastTimings относится к текущему снимку,
Clear во время Run его не стирает. Переключение profiling действует со следующего
Run. Повторный Run бросает logic_error до изменения состояния.

Все обращения принадлежат потоку создания; доступ из другого потока бросает
logic_error. Scheduler нельзя копировать/перемещать; уничтожать его следует на
потоке владельца, после Run. Ссылку LastTimings нельзя передавать другим потокам
или удерживать через изменение scheduler. Уничтожение самого scheduler из его
callback запрещено, как и для других объектов с активным методом.

Регрессии `sage_scheduler_tests`: self-remove и lifetime захвата, 1024 добавления
с перевыделением, replacement, self-replacement с mutable состоянием, clear/add,
исключение callback, timings, reentrant Run, следующий запуск после отказа и
отказ всех публичных операций с чужого потока.

### Закрыто: CPU-бюджет и работа кадра при streaming

`TextureStreamer` использует ограниченные слоты запросов/результатов и резервирует
CPU-память до чтения/декодирования. Ограничены encoded input (диск и SPAK),
размеры/RGBA изображения, scratch stb и очередь готовых данных. При нехватке
бюджета worker ждёт; при заполненной очереди новый запрос отклоняется для
повтора вызывающей стороной. Неограниченной очереди повторов нет.

`PumpAsyncUploads` ограничен исходными RGBA-байтами, количеством результатов и
мягким временем между загрузками. Исключения декодирования/выделения становятся
failure results; отказ GPU сохраняет плейсхолдер и завершает Pending. Stop
отменяет backlog и ждёт только текущий decode, а не всю очередь. Смена проекта
останавливает старый worker до очистки кэша/смены VFS.

Регрессионные проверки покрывают резервирование памяти, backpressure, лимиты
pump, injected bad_alloc/unknown exception в настоящем worker, входные лимиты,
SPAK, GPU failure, restart и shutdown с 4096 запросами. Жёсткий deadline для
одного driver upload/OS read не заявляется; RSS/OOM большой игры не измерены.
Полный контракт: [texture-streaming.md](texture-streaming.md).

### P2. Модули мира остаются одной большой SCC

`anim/audio/ecs/gi/net/render/scene/ui` образуют одну SCC; baseline содержит
223 точные записи существующего долга. Включений вверх scanner не обнаружил.
SCC не означает, что всё сломано, но означает отсутствие независимости этих
восьми частей. Например, Scene публично включает render/anim/ui и раскрывает
EnTT registry. Само выделение классов `ResourceCache`, `TextureStreamer`,
`VRAMBudgetManager` улучшает локальную ответственность, но не разрывает граф.

Постепенный путь: отделять данные сцены и ссылки от реализаций render/audio/UI,
вводить небольшие контракты/события у владельца данных; начинать с обратных
зависимостей потребителей сцены, а не дробить каталоги ради числа модулей.
Изменения проводить с адаптерами и переходными заголовками. Критерий —
уменьшение конкретных рёбер/SCC и возможность собрать выбранную подсистему
без её прежнего потребителя.

### P2. Vulkan — эксперимент, а не готовая замена основного backend

`Application.cpp::ChooseBackend` содержит experimental gate;
`VulkanDevice.cpp::BindDefaultFramebuffer` явно не имеет swapchain.
GL-подобная форма RHI, один command stream, синхронные flush и uploads
ограничивают развитие. Upload batching улучшает один участок и не завершает
presentation, многокадровость или управление временем жизни ресурсов кадра.

Отдельный lifetime-риск по реализации: `VulkanImage::Destroy` немедленно
уничтожает views/image, а команды кадра могут быть записаны, но ещё не отправлены.
Если ресурс отпустить между записью draw и `FlushCommands`, одного ожидания
уже отправленной очереди недостаточно. Новый staging-путь этого не создаёт,
но и не решает. GPU-воспроизведение этого сценария в данной сессии не выполнено.
Для production Vulkan нужны удержание ресурсов до frame completion,
retirement queue/fences, swapchain и validation/image/lifetime stress suite.

### P2. Контексты сервисов не равны полной независимости экземпляров

Документированный supported mode пока один `Application`; `Application`,
текущий `GraphicsDevice`, primary Window и каталог компонентов имеют
состояние уровня процесса. Несколько изолированных CPU-контекстов и их
thread bindings допустимы, несколько независимых окон/GPU-приложений — нет.
Thread binding не делает Scene, ResourceManager или scheduler потокобезопасными;
владение потоком в этих API не закреплено систематическими diagnostics.

Это допустимое ограничение текущей версии. Дальнейшую разработку нужно вести
внутри него, не рекламируя multi-instance по одному лишь наличию EngineContext.
Если такой режим понадобится — отдельная миграция state и owner-thread checks.

### P2. Source extension есть; независимого бинарного SDK и минимальных feature targets нет

`sage::engine` — одна статическая цель с широкими публичными зависимостями
(GLFW/glad/sol2/EnTT/JSON/GLM/stb). Это корректный consumer contract текущих
заголовков, но не набор независимо подключаемых core/scene/render libraries.
Текущие options выключают приложения/tools/UI и некоторые backend-зависимости;
они не исключают каждую подсистему мира из engine. Установка SDK с install/export
также не является проверенным deliverable этого этапа.

C++ ComponentType callbacks и EditorPlugin API требуют совместимых toolchain/CRT;
реестр компонента сам по себе не удерживает DLL. Успешный unload в fixture
проверяет предписанный порядок, не обещает безопасный произвольный hot-unload.
Стабильный ABI следует вводить лишь при реальной необходимости: versioned host
function table, явные ownership/error rules и адаптер к текущему source API.

## Что именно проверено в этой сессии

- Release-сборка `sage_upload_benchmark` из production RHI/backend/core sources;
  `sage_upload_readback` прошёл на RTX 3050. A/B raw samples сохранены отдельно.
- Сборка внешнего `sage_consumer` и `sage_extension_tests`; CTest: consumer и
  19 проверок registry/extensions прошли. Engine в этом consumer собран без
  Vulkan/Jolt. Это не проверка всей матрицы features.
- 9 Python regression tests scanner; проверки layers/RHI/components и diff whitespace.
- Повторно запущены существующие бинарники lifecycle suite, jobs (2) и packs
  (13): прошли. Их полный rebuild в рамках этой сессии не выполнялся.

Полные `sage_tests`, эталонные render frames, Editor/TestGame smoke, Linux,
MSVC, sanitizers, несколько GPU и длительная реальная игровая нагрузка здесь
не проверены. В рабочем дереве отсутствовали собранные полные unit/render
executables. Наличие соответствующих CI-описаний не доказывает успешность их
последнего запуска. Локально не установлены Vulkan validation layers.

## Решение для дальнейшей разработки

Продолжать на существующей основе. Новые компоненты, сериализацию, editor
инструменты и игровые системы можно добавлять сейчас с сохранением текущих
контрактов scheduler и bounded streaming. Далее разбивать SCC по конкретным
границам данных и расширять проверку целых приложений.

Следующий критерий «стабилизированная основа» — не количество возможностей:
закреплённая mutation policy, bounded streaming и shutdown (реализованы), полный зелёный
unit/render/smoke прогон из чистой сборки на заявленных платформах, проверка
ошибок и main-thread ownership. Production Vulkan/ABI/multi-instance могут
оставаться отдельными необязательными направлениями, пока продукт их не требует.

Подробности измерений и повторения: [upload-performance.md](upload-performance.md).

## OpenGL review follow-up — 25 November 2026

Release scope: 0.5 targets OpenGL. Other graphics backends are planned for 1.0;
their missing features are not 0.5 release blockers. This follow-up is a targeted
source inspection, not exhaustive verification of every subsystem. No new GPU
fault injection, sanitizer run, or disk-failure reproducer was executed here.

- **P1 — OpenGL texture allocation failure is published as success.**
  `OpenGLResources.cpp:299` constructs GLTexture2D using glTexImage2D and
  glGenerateMipmap without checking allocation/upload errors. `OpenGLDevice.cpp:261`
  returns the wrapper unconditionally. ResourceManager's transactional replacement
  only detects exceptions/null returns: an actual GL error can therefore replace
  a valid texture with an incomplete one and report a successful upload.
  Require checked creation, rollback of newly allocated GL objects, and a test
  injecting GL_OUT_OF_MEMORY/invalid dimensions while preserving the old texture.
- **P1 — Scene JSON and baked lightmaps are not one save transaction.**
  `SceneSerializer.cpp:301` commits JSON before SavePages. `LightBaker.cpp:617`
  writes HDR pages directly to their final paths and only logs failures. A failed
  write may overwrite a previous page while Save returns normally; JSON and pages
  can represent different saves. Require generation-specific staged pages and
  an atomic manifest/JSON commit, propagated errors, and interrupted-save tests.
- **P2 — Shader failure leaks GL objects.** `OpenGLResources.cpp:15-58` throws
  on compilation without deleting that shader; fragment failure also leaves the
  successful vertex shader, and link failure leaves program and both shaders.
  Constructor failure does not invoke the class destructor. Repeated shader edits
  can accumulate driver resources. Require local RAII ownership until successful
  linking and repeated compile/link-failure resource-count tests.
- **P2 — Packed RGB uploads assume four-byte row alignment.**
  `OpenGLResources.cpp:306-334` sets unpack alignment only for single-channel
  images. Packed RGB8 rows with width not divisible by four are read with padding
  under the default GL state, although stb provides tight rows. This can corrupt
  pixels and read beyond the client buffer. Require scoped unpack alignment for
  all supported formats and odd-width RGB readback/ASan regression checks.

These findings do not establish a reproduced P0 crash. They identify concrete
failure paths for the supported OpenGL release. Existing SCC/module coupling
remains architectural debt rather than evidence that a rewrite is required.

### OpenGL 2D texture upload follow-up — 26 November 2026

OpenGL now checks texture creation through storage allocation, mipmap generation,
and sampler setup. On failure it deletes the unpublished texture and propagates
the GL error to the caller. Replacement preserves the previously published
texture and its metadata. The upload restores the previous binding and unpack
alignment, and accepts tightly packed RGB rows of odd widths.

`sage_render_tests_texture_upload` injects allocation and mipmap failures,
checks object deletion and pixel readback, and verifies a successful retry.
It also checks an oversized texture rejection from the driver and packed RGB
readback. The memory failures are simulated at the GL call boundary.

### Scene/lightmap save transaction follow-up — 26 November 2026

Scene saves write HDR pages into an exclusively created directory
`<scene filename>.gi-<generation>/page<N>.hdr`. HDR encoding uses stb callbacks;
the resulting bytes go through the checked atomic file writer, including close
and flush checks. Empty or malformed page data is rejected. A page failure
throws and attempts to remove the unpublished generation.
Only after every page succeeds does the atomic JSON replacement publish
`gi.pageGeneration`. A failed JSON replacement preserves the previous JSON and
its pages. Legacy scenes without this field still read adjacent `_gi_page<N>.hdr`
files; a missing page in an explicit generation never falls back to legacy data.

Validation on Windows/MinGW: `sage_scene_save_tests` passes 22 CPU/Null-backend
checks, including Save/Load across generations, injected short-write/disk-full
failures on each page and the JSON commit, real filesystem page replacement
rejection, a locked JSON target, rollback and retry. `sage_scene_save_interruption`
terminates child processes without unwinding during both page writes and before
JSON publication, verifies that the previous generation is byte-for-byte intact,
and checks a successful retry. Physical disk exhaustion, power loss and POSIX
filesystem durability were not exercised.

Previous committed generations are retained for readers holding the old JSON;
process interruption can also leave unpublished directories. Automatic garbage
collection is not implemented, so repeated saves increase disk usage. These
checks do not promote this Development Build to Stable.

### OpenGL shader constructor lifetime follow-up — 26 November 2026

`GLShaderProgram` keeps compiled stages and the unpublished program in local
RAII owners. Compile failure releases the failing stage; fragment failure also
releases the vertex stage; link failure releases the program and both stages.
Zero names from `glCreateShader`/`glCreateProgram` throw before further GL use.
After successful linking the stages are detached and deleted, and only the
linked program transfers to the wrapper. Diagnostics are built while ownership
is still local, so an exception during logging/string allocation also unwinds
the guards.

Windows/MinGW Release validation on RTX 3050: SageEditor builds;
`sage_render_tests_shader_lifetime` passes four tests covering 32 vertex compile
failures, 32 fragment compile failures, 32 link failures, 24 injected creation
failures and successful creation/destruction after failures. Creation calls are
recorded and `glIsShader`/`glIsProgram` verify that every failed attempt releases
its real driver objects. Link failures preserve the previously active program;
success has no attached shader objects and releases its program on destruction.
Compilation/link failures use real GLSL diagnostics; allocation failures are
simulated by returning zero from the corresponding GL creation call.
`sage_render_tests_texture_upload`, layers/RHI/component checks and diff
whitespace validation also pass. Other drivers/platforms and full editor
Play/Stop/render smoke workflows were not exercised by this focused fix.

### RGB unpack state and broader OpenGL validation — 26 November 2026

2D texture creation and Update now scope the caller's unpack alignment, row
length, skipped rows/pixels, byte swapping and pixel-unpack-buffer binding.
Uploads use tightly packed client memory with alignment 1 and no PBO; all saved
state and the prior 2D binding are restored on return or constructor failure.
The constructor's alignment fix was already present in the texture allocation
follow-up; Update and the remaining unpack state are covered by this follow-up.

The expanded texture test passes 128 RGB8 create/update readback cases: widths
1/3/5/7, three rows, alignments 1/2/4/8 and eight repetitions. Each case starts
with a bound PBO and non-default row/skip/swap state, verifies restoration, then
injects image/mipmap failures and verifies restoration and object deletion.
The shader lifetime test and scene-save/interruption tests also pass against the
rebuilt Development Build. SageEditor, SagePlayer, TestGame and the render suite
were built with the existing Windows/MinGW Release configuration on RTX 3050.

The full render run, using a copy of the committed references under build/,
reports 577 passes and two failures: lens_flare differs in 5.79% of pixels
(2% allowed), and the cache-load timing assertion fails. The properties-only
run reports 560 passes and the same cache timing failure. Initial missing-font
failures were resolved by supplying the expected relative font fixture; source
references were not updated. Soak checks pass: 200 identical frames, no GPU
object growth over 30 frames, eight render lifecycle cycles, scene swaps,
resolution sweep and resize churn.

Editor self-test was run with copied assets and a built native example plugin.
Plugin rollback and GI bake pass; the overall result is SELFTEST: FAIL due to
AI Graph/Visual Script execution checks. Frame checks also report VIEWPORT_INPUT,
AI_GRAPH and LUA_TESTS failures (Lua fixture copy reports File exists). Process
exit 0 and a screenshot are not treated as a passing editor smoke test.
The full sage_tests build stops in test_scripting.cpp because InputSystem is
incomplete and InputEvent/Key declarations are missing. These failures remain
recorded; they were not suppressed or repaired through unrelated engine changes.

TestGame's normal and 4096-cube stress runs both complete 1800 frames with
exit 0, a screenshot, serialization round-trip PASS, pickups and portal
transitions to room2, without ERROR messages. A 60 FPS cap allows enough game
time for the autopilot on this GPU; 400 uncapped frames were insufficient.
The game packaged by editor self-test also launches through its copied
SagePlayer executable, renders ten frames, writes a screenshot and exits 0.

Artifacts/logs for this run are under build/opengl-smoke-2026-11-26/; build logs
are build/opengl-final-build.log and build/opengl-unit-build.log. Layer, RHI,
component and whitespace checks pass. The broader validation is not fully green
and does not establish Stable status.
