#pragma once
#include <memory>
#include <optional>

// ---------------------------------------------------------------------------
// EngineContext — ЯВНЫЙ владелец подсистем одного экземпляра движка.
//
// Зачем он есть. Кэш ресурсов, база ассетов, пул задач, каталог пост-эффектов,
// набор render-текстур, реестр импортёров и настройки были семью независимыми
// функциями-статиками (`static X inst; return inst;`). У такой конструкции три
// беды, и все три уже стоили движку крови:
//
//   1. ВРЕМЯ ЖИЗНИ НИКОМУ НЕ ПРИНАДЛЕЖИТ. Статик разрушается обработчиком
//      выхода процесса — то есть ПОСЛЕ окна и графического устройства. Кэш
//      ресурсов освобождал буферы видеокарты, когда контекста уже нет, и
//      движок падал с кодом 139 в момент, когда в логе всё написано и причина
//      не видна (см. tests/exit_probe.cpp и docs/history.md). Лечилось это
//      сначала ручным `Clear()` у каждого потребителя, потом сознательной
//      утечкой (`static X* r = new X()` в RenderTextureRegistry) — оба лечения
//      прячут болезнь, а не убирают её.
//   2. ДВУХ ЭКЗЕМПЛЯРОВ НЕ БЫВАЕТ. Тест не может поднять чистый кэш ресурсов,
//      не задев соседний тест в том же процессе: состояние течёт между
//      проверками, и порядок запуска начинает влиять на результат.
//   3. ЗАВИСИМОСТЬ НЕ ВИДНА В ПОДПИСИ. `ResourceManager::Instance()` посреди
//      функции не виден ни в заголовке, ни в конструкторе — узнать, что класс
//      требует живого кэша, можно только прочитав его целиком.
//
// Что делает контекст. Он ВЛАДЕЕТ всеми семью подсистемами и разрушает их в
// порядке, обратном созданию, ПОКА ЖИВО графическое устройство: порядок
// разрушения перестаёт быть вопросом удачи и становится строкой кода.
// Application создаёт контекст первым и убивает последним.
//
// Как им пользоваться. Классу, которому нужна подсистема, её ПЕРЕДАЮТ —
// ссылкой в конструкторе или параметром. `EngineContext::Current()` оставлен
// для мест, куда ссылку пока не протащили, и для совместимости старых
// `X::Instance()`; это не рекомендуемый способ, а переходный мост.
//
// В тестах — `ScopedEngineContext`: поднимает свой контекст на время проверки
// и возвращает предыдущий обратно, так что проверки перестают делить состояние.
// ---------------------------------------------------------------------------

class ResourceManager;

namespace sage {

class JobSystem;
class AssetDatabase;
struct EngineConfig;

namespace rhi { class GraphicsDevice; }
namespace render { class PostEffectCatalog; class RenderTextureRegistry; }
namespace assets { class ImporterRegistry; }

class EngineContext {
public:
    EngineContext();
    ~EngineContext();

    EngineContext(const EngineContext&) = delete;
    EngineContext& operator=(const EngineContext&) = delete;

    // --- Подсистемы ---------------------------------------------------------
    ResourceManager& Resources() const { return *m_resources; }
    AssetDatabase& Assets() const { return *m_assets; }
    JobSystem& Jobs() const { return *m_jobs; }
    EngineConfig& Config() const { return *m_config; }
    render::PostEffectCatalog& PostEffects() const { return *m_postEffects; }
    render::RenderTextureRegistry& RenderTextures() const { return *m_renderTextures; }
    assets::ImporterRegistry& Importers() const { return *m_importers; }

    // Графическое устройство контексту НЕ принадлежит: им владеет Application
    // (оно создаётся вместе с окном и умирает вместе с ним). Контекст лишь
    // знает текущее, чтобы подсистемы спрашивали его у контекста, а не у
    // собственного статика.
    rhi::GraphicsDevice* Device() const { return m_device; }
    void SetDevice(rhi::GraphicsDevice* device) { m_device = device; }

    // Освобождает ресурсы видеокарты, пока устройство ещё живо. Зовётся
    // Application'ом перед сносом устройства; идемпотентен.
    void ReleaseGpuResources();
    // Terminal owner-thread shutdown phase, before detaching scene/layers.
    // All synchronous job callers must have returned. Idempotent.
    void Quiesce();

    // --- Текущий контекст вызывающего потока --------------------------------
    //
    // Бросает, если контекста нет: «подсистема запрошена вне Application» —
    // это ошибка сборки программы, а не ситуация, которую стоит молча терпеть.
    static EngineContext& Current();
    // Новый поток не наследует контекст. JobSystem привязывает его на время
    // задачи; прочие потоки используют EngineContextBinding явно.
    static EngineContext* CurrentOrNull() { return s_current; }
    // Возвращает предыдущий — вызывать через EngineContextBinding либо
    // явно вернуть его на место до уничтожения привязанного контекста.
    static EngineContext* SetCurrent(EngineContext* context) noexcept {
        EngineContext* previous = s_current;
        s_current = context;
        return previous;
    }

private:
    friend class Application;
    void BeginApplicationSession();
    std::unique_ptr<AssetDatabase> m_assets;
    // База должна пережить кэш, включая unwind частичного конструктора.
    std::unique_ptr<ResourceManager> m_resources;
    std::unique_ptr<JobSystem> m_jobs;
    std::unique_ptr<EngineConfig> m_config;
    std::unique_ptr<render::PostEffectCatalog> m_postEffects;
    std::unique_ptr<render::RenderTextureRegistry> m_renderTextures;
    std::unique_ptr<assets::ImporterRegistry> m_importers;

    rhi::GraphicsDevice* m_device = nullptr;

    static inline thread_local EngineContext* s_current = nullptr;
};

// Невладеющая привязка существующего контекста к вызывающему потоку.
// Контекст должен пережить область и все выполняемые в ней задачи.
class EngineContextBinding {
public:
    explicit EngineContextBinding(EngineContext* context) noexcept
        : m_previous(EngineContext::SetCurrent(context)) {}
    ~EngineContextBinding() { EngineContext::SetCurrent(m_previous); }
    EngineContextBinding(const EngineContextBinding&) = delete;
    EngineContextBinding& operator=(const EngineContextBinding&) = delete;
private:
    EngineContext* m_previous;
};

// Контекст на время области видимости — для тестов и утилит, у которых нет
// Application. Предыдущий контекст восстанавливается, даже если проверка упала
// с исключением (деструктор отрабатывает при раскрутке стека).
//
// Контекст хранится в optional и разрушается ЯВНО в теле деструктора, а не
// после него. Иначе (обычное поле) тело деструктора сначала вернуло бы
// предыдущий контекст, и только потом поле разрушилось бы — подсистемы,
// спрашивающие EngineContext::Current() при своём сносе (кэш ресурсов,
// воркеры), видели бы ЧУЖОЙ контекст и чистили бы его.
class ScopedEngineContext {
public:
    ScopedEngineContext() : m_previous(EngineContext::CurrentOrNull()) {
        // Создание может бросить — тогда текущий контекст не тронут.
        m_context.emplace();
        EngineContext::SetCurrent(&*m_context);
    }
    ~ScopedEngineContext() {
        // Сначала полностью разрушить свой (пока он текущий), потом вернуть
        // предыдущий — порядок, на котором держатся вложенные контексты.
        m_context.reset();
        EngineContext::SetCurrent(m_previous);
    }

    ScopedEngineContext(const ScopedEngineContext&) = delete;
    ScopedEngineContext& operator=(const ScopedEngineContext&) = delete;

    EngineContext& operator*() { return *m_context; }
    EngineContext* operator->() { return &*m_context; }
    EngineContext& Get() { return *m_context; }
    EngineContext* Previous() const { return m_previous; }

private:
    EngineContext* m_previous;
    std::optional<EngineContext> m_context;
};

} // namespace sage
