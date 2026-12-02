# M01 — явные зависимости и lifecycle

26.11.2026 · **Development Build** · M01 **Готов** в объёме lifecycle-контракта.
Окончательные результаты и ограничения: [протокол M00/M01](m00-m01-validation.md).
Полная CI и общая unit/render валидация не объявляются зелёными.
Пользователь разрешил начать M01 после отчёта M00. Это разрешение не закрывает
обнаруженные ошибки валидации и не означает принятие performance budgets.

Исходный HEAD: `dba27ea892d7e7a46527cf84f9551a03be27f361`.
Ветка: `m01-lifecycle`. Изменения выполняются поверх существующего dirty tree;
пользовательский diff сохранён локально в `build/m01-evidence/before.patch`,
хеши исходного дерева — `before.json`. Коммитов и push на этом шаге нет.

## M01a: ресурсный кэш и upload pump

План файлов: `Application.cpp`, `EngineContext.h`, `app/EngineContext.cpp`,
`ResourceManager.h/.cpp`, `ResourceManagerDetail.h`, `tests/CMakeLists.txt`,
новый `tests/test_context_resources.cpp`, этот документ, architecture и roadmap.

Application использует свой `m_context->Resources()` для upload pump.
EngineContext создаёт ResourceManager с явной ссылкой на собственную AssetDatabase.
Пути и cache keys вычисляются через эту базу даже при чужой текущей привязке
или без текущего контекста. Форматы, Lua API и семантика cache keys сохранены.

AssetDatabase объявлена и создаётся перед ResourceManager, освобождается после
него. Этот порядок действует и при раскрутке частично созданного EngineContext:
деструктор самого контекста в таком случае не вызывается, работают деструкторы
успешно созданных полей.

Default-конструктор ResourceManager сохраняет прежнее позднее разрешение базы
через Instance для совместимости. Новый код передаёт AssetDatabase явно;
она должна пережить ResourceManager. Владение базой не передаётся.

Измеримый список изменённых legacy sites:

| Место | До | После |
|---|---|---|
| `Application::Run` upload pump | `ResourceManager::Instance()` | явный контекст приложения |
| Owned ResourceManager: Locate/CacheKey | всегда текущая `AssetDatabase::Instance()` | переданная база владельца |
| Default ResourceManager | lookup текущей базы | legacy fallback сохранён |

В Application удалён один вызов Instance. В Locate lookup перенесён из inline
helper в ветку совместимости; статическое число вызовов там не сократилось,
но owned-путь его больше не исполняет. Regex-метрика M00 с обычными Get и
комментариями не выдаётся за число service locator calls.

## Владение и порядок завершения

```mermaid
flowchart TD
    Entry["SAGE_MAIN / внешний владелец"] --> Context[EngineContext]
    App[Application] --> Window[Window]
    App --> Device[GraphicsDevice]
    App --> Layers[Layers / scene / systems]
    App -. "borrowed или owned fallback" .-> Context
    Context --> Assets[AssetDatabase]
    Context --> Resources[ResourceManager]
    Context --> Jobs[JobSystem]
    Resources -. "borrowed; переживает кэш" .-> Assets
    Resources --> Streamer[TextureStreamer]
    Context -. "borrowed" .-> Device
```

Уже существующий startup: binding → Window → device Init/viewport → jobs →
публикация device/current/Application. Ошибка до публикации раскручивает поля;
binding возвращает предыдущий контекст. PushLayer откатывает частичный OnAttach
через OnDetach, сохраняя исходное исключение.

Уже существующий shutdown Application: binding владельца → Shutdown jobs +
SetEnabled(false) → обратные OnDetach с изоляцией исключений → уничтожение слоёв →
ReleaseGpuResources → снятие device pointers → device → Window → восстановление
предыдущей привязки. EngineContext повторно останавливает jobs и очищает GPU-кэш
идемпотентно; M01a исправляет относительный порядок resources/assets.

Ограничения исходного M01a (закрыты реализацией M01b ниже):

- JobSystem требует внешней синхронизации Shutdown с Dispatch/ParallelFor;
  это синхронные API. SetEnabled(false) запрещает lazy worker startup,
  но callbacks всё ещё могут исполняться последовательно. Общего admission
  barrier для всех служб пока нет.
- TextureStreamer останавливается в ResourceManager::Clear на шаге
  ReleaseGpuResources, после OnDetach. Смена проекта имеет свой Stop в
  ForgetProjectAssets. Отдельный контракт quiesce до уничтожения слоёв/VFS
  и запрет повторного старта из callbacks — следующий срез M01b.
- Ссылки shared_ptr, удержанные внешним клиентом после Application, не становятся
  автоматически безопасными GPU-ресурсами. Несколько одновременных GPU
  Applications не поддерживаются.

## Проверки

Используется Release-конфигурация `build/audit-m00`, editor OFF; зависимости
берутся из существующего локального cache, как в M00. Новый `sage_context_tests`
линкует `sage::engine`, но не frontend редактора. Это CPU-тесты без создания окна;
это ещё не минимальный независимый core/world target из M03.

Добавленные регрессии проверяют одинаковое имя материала в двух проектах,
маршрутизацию к базе владельца при чужом current, relative/absolute alias,
reload, работу явно переданной базы без current, default bridge, повторную
очистку, три последовательных контекста и восстановление внешнего после
исключения. В focused target также входят существующие binding/jobs/resources
tests. Общий sage_tests продолжает включать эти регрессии.

Фактически выполнено на Windows 11 / MinGW GCC 14.2 / RTX 3050:

```powershell
cmake -S . -B build/audit-m00
cmake --build build/audit-m00 --target sage_context_tests sage_lifecycle_tests sage_exit_probe -j 4
cmake --build build/audit-m00 --target sage_streaming_tests -j 4
ctest --test-dir build/audit-m00 --output-on-failure -R '^sage_(context|lifecycle|streaming)_tests$'
Push-Location build/m01-evidence
& ../audit-m00/tests/sage_exit_probe.exe
Pop-Location
python scripts/check_layers.py
python scripts/check_rhi_boundary.py
python scripts/check_components.py
python -X utf8 -m unittest discover -s scripts/tests -v
```

Сборки успешны: 60 и 4 шага соответственно. CTest: **3/3 suites passed**,
context — **59**, lifecycle — **8**, streaming — **61** внутренних тестов.
Exit probe: **exit 0**, взят настоящий GPU-примитив; существующие проверки
ошибки создания окна, частичного attach, reverse detach и восстановления
внешней привязки прошли. Ожидаемые injected ошибки окна/OnDetach в логе
не скрывались. GPU-проба выполнена с OpenGL на этой машине.

Запущены все 12 `scripts/check_*.py`: **11 прошли**, localization сохранил
**9 замечаний**, уже зафиксированных в M00. Scanner regression: **9/9**.
Layers: **219 exact records / одна SCC**, без изменения allowlist/baseline.
`git diff --check` изменённых tracked файлов прошёл.
Локальные логи: `build/m01-evidence/` (configure/build/ctest/test-details,
exit-probe, guards, sanitizer-probe). Полные sage_tests/render suites в этом
срезе не пересобирались и не прогонялись; известные неуспехи M00 остаются
открытыми, а не считаются подтверждённо исправленными.

ASan/UBSan недоступны в установленном MinGW GCC 14.2: даже минимальный
`c++.exe -fsanitize=address,undefined ...` не линкуется — отсутствуют `-lasan`,
`-lubsan`. Это не успешный sanitizer gate. Linux/MSVC/macOS и редактор не проверены.

## M01b: quiesce и GPU queries

`EngineContext::Quiesce()` вызывается Application до первого OnDetach, а также
деструктором контекста. Jobs закрывают admission, дожидаются воркеров и запрещают
новые Dispatch/ParallelFor/Initialize с непустой работой, включая последовательный
fallback. Повторный Quiesce допустим. Вызов из собственной задачи отвергается
до изменения состояния. Shutdown остаётся совместимым способом перенастройки
пула вне teardown. SetEnabled не открывает admission.

ResourceManager закрывает admission async-загрузок, останавливает TextureStreamer
(отмена backlog/ready, join активного decode) и снимает Pending у записей.
Текстуры и материалы остаются живыми до обычного ReleaseGpuResources после
уничтожения слоёв. Clear и ForgetProjectAssets не открывают admission заново.
Отклонённый GetTextureAsync возвращает nullptr, PumpAsyncUploads возвращает 0.
Синхронное чтение уже существующих ресурсов в OnDetach остаётся допустимым.

Только composition Application может открыть следующую сессию того же контекста:
закрытый private BeginApplicationSession вызывается после создания устройства,
перед Initialize jobs. OnDetach не имеет доступа к этому мосту. Exit probe
проверяет второй Application с тем же внешним контекстом.

Профилировщик сохранял GPU timestamp query handles в process-wide State без
освобождения. Добавлен явный `profile::Shutdown(device)` после слоёв/кэшей,
до device: уничтожает все queries, сбрасывает CPU history и состояние сессии.
Ручной render harness также вызывает его до уничтожения своего device.
CPU fake-device regression проверяет баланс Create/Destroy в двух сессиях,
включая disabled profiler и повторный Shutdown.

Контракт потоков не расширен: Quiesce вызывается на owner thread вне callback
и после возврата всех синхронных Dispatch/ParallelFor. Конкурентный Shutdown с
внешним submitter не поддерживается. Streaming остаётся owner-thread API.
Несколько одновременных GPU Applications не обещаются.

Новые регрессии: отказ admission после quiesce; Clear/project reset не возобновляют
async работу; отмена настоящей очереди decode с NullDevice до очистки GPU cache;
отказ Quiesce из задачи без изменения состояния; OnDetach видит закрытые jobs
и streaming; повторный Application; явное освобождение profiler queries.

## Завершение валидации

Результаты окончательной сборки и проверок M00/M01 фиксируются в
[итоговом протоколе](m00-m01-validation.md). Исторические результаты M01a выше
относятся к первому срезу и не подменяют окончательный прогон.
