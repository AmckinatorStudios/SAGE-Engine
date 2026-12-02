// ============================================================================
//  sage_exit_probe — программа, которая просто ЗАВЕРШАЕТСЯ.
//
//  ЗАЧЕМ ОТДЕЛЬНАЯ ПРОГРАММА. Падение здесь случается ПОСЛЕ main: в обработчике
//  выхода процесса, когда разрушаются статические объекты движка. Ни один
//  обычный тест этого не увидит — прогон уже закончен, отчёт напечатан, лог
//  закрыт, — и снаружи это выглядит как «код возврата 139» без единой строки о
//  причине. Проверить такое можно только КОДОМ ВОЗВРАТА отдельного процесса, что
//  и делает smoke-тест.
//
//  ЧТО ИМЕННО ЛОМАЕТСЯ. Кэш ресурсов (sage::render::ResourceManager) —
//  функция-статик: он разрушается обработчиком выхода, УЖЕ ПОСЛЕ того как
//  ~Application уничтожил окно, устройство и графический контекст. Освобождение
//  буфера видеокарты в этот момент — вызов по указателю на функцию, которой
//  больше нет.
//
//  ПОЧЕМУ ЭТО ПРОБА, А НЕ ТЕСТ. Обходной путь — позвать
//  ResourceManager::Clear() у себя в OnDetach — знали все четыре потребителя
//  движка (редактор, плеер, тестовые приложения), и ни один из них не был обязан:
//  знание жило в памяти авторов, а не в движке. Проба НАРОЧНО этого не делает —
//  она играет роль ПЕРВОЙ ИГРЫ, НАПИСАННОЙ ПО ДОКУМЕНТАЦИИ, то есть ровно того
//  кода, который пишет новый человек: создать Application, положить слой, взять
//  модель из кэша.
//
//  ПОЧЕМУ КУБ ИЗ КЭША. Нужен любой объект, который переживёт контекст. Примитив
//  из общего кэша — самый честный случай: его берут все и всегда.
// ============================================================================
#include <atomic>
#include <memory>
#include <stdexcept>

#include "sage/app/Application.h"
#include "sage/app/GameModule.h"
#include "sage/core/EngineContext.h"
#include "sage/core/JobSystem.h"
#include "sage/core/Log.h"
#include "sage/render/ResourceManager.h"

namespace {

struct LifecycleState {
    int Detached = 0;
    int Destroyed = 0;
    bool WorkersStopped = true;
    std::string Order;
};

class LifecycleLayer final : public sage::Layer {
public:
    LifecycleLayer(LifecycleState& state, std::string id, bool failAttach, bool failDetach)
        : Layer(std::move(id)), m_state(state), m_failAttach(failAttach), m_failDetach(failDetach) {}
    ~LifecycleLayer() override { ++m_state.Destroyed; }
    void OnAttach() override {
        if (m_failAttach) throw std::runtime_error("attach-failure");
    }
    void OnDetach() override {
        ++m_state.Detached;
        m_state.Order += Name();
        // Откат OnAttach идёт при живом пуле; штатная остановка — после join.
        if (!m_failAttach) {
            m_state.WorkersStopped &= sage::JobSystem::Get().WorkerCount() == 0;
            auto& context = sage::EngineContext::Current();
            if (context.Jobs().AcceptingWork() || context.Resources().AcceptingAsyncWork() ||
                context.Resources().GetStats().PendingAsync != 0)
                m_state.WorkersStopped = false;
            bool rejected = false;
            try { context.Jobs().Dispatch({[&] { m_state.WorkersStopped = false; }}); }
            catch (const std::logic_error&) { rejected = true; }
            m_state.WorkersStopped &= rejected;
        }
        if (m_failDetach) throw std::runtime_error("detach-failure");
    }
private:
    LifecycleState& m_state;
    bool m_failAttach;
    bool m_failDetach;
};

class ExitProbeLayer : public sage::Layer {
public:
    ExitProbeLayer() : sage::Layer("ExitProbe") {}

    void OnAttach() override {
        // GPU-объект из ОБЩЕГО кэша: он и переживёт контекст, если кэш не закрыть.
        // Имена без пространства имён — так их зовут и движок, и игры:
        // ResourceManager и Mesh живут в глобальном (см. ResourceManager.h).
        m_cube = ResourceManager::Instance().GetCube();
        LOG_INFO("ExitProbe") << "примитив из кэша взят ("
                              << (m_cube ? "есть" : "нет") << ")";
    }

    void OnUpdate(float) override {
        // Несколько кадров — чтобы приложение успело пожить как настоящее, а не
        // выйти из конструктора.
        // Пул задач в работе до самого выхода: Application обязан остановить
        // воркеры ДО того, как снесёт кэш ресурсов и устройство (порядок
        // сноса — в ~Application и ~EngineContext).
        sage::JobSystem& jobs = sage::EngineContext::Current().Jobs();
        jobs.SetEnabled(true);
        std::atomic<int> touched{0};
        jobs.ParallelFor(256, [&](std::size_t b, std::size_t e) { touched += (int)(e - b); }, 16);
        if (touched.load() != 256) LOG_ERROR("ExitProbe") << "пул задач потерял работу";
        if (++m_frames >= 3) sage::Application::Get().Close();
    }

    // OnDetach НАРОЧНО пуст: в этом весь смысл пробы (см. заголовок файла).
    // Clear() здесь означал бы «проба проверяет обходной путь», а проверять надо
    // ОТСУТСТВИЕ нужды в нём.

private:
    std::shared_ptr<Mesh> m_cube;
    int m_frames = 0;
};

} // namespace

sage::Application* sage::CreateApplication(int, char**) {
    Log::Init("sage_exit_probe.log");

    // РОВНО ТО, ЧТО ПИШЕТ НОВАЯ ИГРА: конфигурация с окном поменьше, чтобы проба
    // не мешала тому, кто сидит за машиной, и слой поверх.
    sage::AppConfig config;
    config.Title = "SAGE Exit Probe";
    config.Width = 320;
    config.Height = 240;
    config.VSync = false;

    // GLFW отвергает неположительную ширину. После этого отказа тот же
    // процесс обязан создать приложение: singleton не должен пережить ctor.
    sage::AppConfig invalid = config;
    invalid.Width = 0;
    invalid.Mode = sage::WindowMode::Windowed;
    bool rejected = false;
    try { sage::Application failed(invalid); }
    catch (const std::runtime_error&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Application accepted invalid window size");
    if (sage::EngineContext::Current().Device())
        throw std::runtime_error("Failed Application published its device");

    // Явный внешний контекст и его привязка живут только на время приложения.
    auto* previous = sage::EngineContext::CurrentOrNull();
    {
        sage::EngineContext context;
        LifecycleState partial, shutdown;
        bool contextRejected = false;
        try { sage::Application failed(context, invalid); }
        catch (const std::runtime_error&) { contextRejected = true; }
        if (!contextRejected || context.Device() || sage::EngineContext::CurrentOrNull() != previous)
            throw std::runtime_error("Failed Application did not restore explicit context");
        {
            sage::Application probe(context, config);
            bool caught = false;
            try { probe.PushLayer(std::make_unique<LifecycleLayer>(partial, "P", true, true)); }
            catch (const std::runtime_error& error) {
                caught = std::string(error.what()) == "attach-failure";
            }
            if (!caught || partial.Detached != 1 || partial.Destroyed != 1)
                throw std::runtime_error("Layer attach rollback failed");
            probe.PushLayer(std::make_unique<LifecycleLayer>(shutdown, "1", false, false));
            probe.PushLayer(std::make_unique<LifecycleLayer>(shutdown, "2", false, true));
        }
        if (shutdown.Order != "21" || shutdown.Destroyed != 2 || !shutdown.WorkersStopped)
            throw std::runtime_error("Layer shutdown order failed");
        if (context.Device() || sage::EngineContext::CurrentOrNull() != previous)
            throw std::runtime_error("Application did not restore its context binding");
        // A later Application can reuse the explicit context; only composition
        // reopens admission, never a layer callback during detach.
        {
            sage::Application next(context, config);
            if (!context.Jobs().AcceptingWork() || !context.Resources().AcceptingAsyncWork())
                throw std::runtime_error("Sequential Application did not reopen admission");
            context.Jobs().Dispatch({[] {}});
        }
    }

    auto app = std::make_unique<sage::Application>(config);
    app->PushLayer(std::make_unique<ExitProbeLayer>());
    return app.release();
}

SAGE_MAIN()
