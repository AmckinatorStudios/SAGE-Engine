#include "sage/core/JobSystem.h"
#include "sage/core/EngineContext.h"
#include "sage/core/Log.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <exception>
#include <future>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace sage {

namespace {
// Воркер не должен ждать очередь своего пула: свободных воркеров может не быть.
thread_local const JobSystem* workerPool = nullptr;
struct PoolExecution {
    const JobSystem* Previous;
    explicit PoolExecution(const JobSystem* pool) : Previous(workerPool) { workerPool = pool; }
    ~PoolExecution() { workerPool = Previous; }
};
}

// --- Внутренний пул: очередь std::function + фоновые воркеры ---
struct JobSystem::Impl {
    std::vector<std::thread> Workers;
    std::mutex M;
    std::condition_variable CV;
    std::deque<std::function<void()>> Q;
    bool Stop = false;

    void WorkerLoop() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lk(M);
                CV.wait(lk, [&] { return Stop || !Q.empty(); });
                if (Stop && Q.empty()) return;
                job = std::move(Q.front());
                Q.pop_front();
            }
            job(); // job сам ловит/сохраняет исключения (см. packaged_task ниже)
        }
    }

    std::future<void> Submit(std::function<void()> fn) {
        auto task = std::make_shared<std::packaged_task<void()>>(std::move(fn));
        std::future<void> fut = task->get_future();
        {
            std::lock_guard<std::mutex> lk(M);
            Q.push_back([task] { (*task)(); });
        }
        CV.notify_one();
        return fut;
    }
};

JobSystem& JobSystem::Get() { return EngineContext::Current().Jobs(); }

JobSystem::JobSystem(EngineContext* owner) : m_owner(owner) {}

JobSystem::~JobSystem() { Shutdown(); }

void JobSystem::Initialize(int workerThreads) {
    if (!m_acceptingWork)
        throw std::logic_error("JobSystem::Initialize: session stopped");
    if (workerPool == this)
        throw std::logic_error("JobSystem::Initialize: нельзя менять пул из его задачи");
    int desired;
    if (workerThreads > 0) {
        desired = workerThreads;
    } else {
        unsigned hw = std::thread::hardware_concurrency();
        desired = hw > 1 ? (int)hw - 1 : 0; // главный поток тоже участвует
    }

    if (m_impl && (int)m_impl->Workers.size() == desired) return; // уже так — no-op
    Shutdown();

    m_impl = std::make_unique<Impl>();
    m_impl->Workers.reserve((size_t)std::max(0, desired));
    try {
        for (int i = 0; i < desired; ++i)
            m_impl->Workers.emplace_back([this] {
                workerPool = this;
                m_impl->WorkerLoop();
                workerPool = nullptr;
            });
    } catch (...) {
        // Отказ создания потока не оставляет частичный пул с joinable threads.
        Shutdown();
        throw;
    }

    LOG_INFO("JobSystem") << "Пул задач: " << desired << " фоновых воркеров (+главный поток = "
                          << (desired + 1) << "-кратный параллелизм)";
}

void JobSystem::Shutdown() {
    if (workerPool == this)
        throw std::logic_error("JobSystem::Shutdown: нельзя останавливать пул из его задачи");
    if (!m_impl) return;
    {
        std::lock_guard<std::mutex> lk(m_impl->M);
        m_impl->Stop = true;
    }
    m_impl->CV.notify_all();
    for (std::thread& t : m_impl->Workers)
        if (t.joinable()) t.join();
    m_impl.reset();
}

int JobSystem::WorkerCount() const {
    return m_impl ? (int)m_impl->Workers.size() : 0;
}

void JobSystem::Quiesce() {
    if (workerPool == this)
        throw std::logic_error("JobSystem::Quiesce: called from its task");
    m_acceptingWork = false;
    Shutdown();
    m_enabled = false;
}

void JobSystem::ParallelFor(std::size_t count,
                            const std::function<void(std::size_t, std::size_t)>& body,
                            std::size_t minPerThread) {
    if (count == 0) return;
    if (!m_acceptingWork) throw std::logic_error("JobSystem::ParallelFor: session stopped");
    EngineContext* context = m_owner ? m_owner : EngineContext::CurrentOrNull();
    EngineContextBinding binding(context);
    if (workerPool == this) { body(0, count); return; }

    // Ленивая авто-инициализация, если Application не подняла пул явно.
    if (m_enabled && !m_impl) Initialize(0);

    const std::size_t workers = m_impl ? m_impl->Workers.size() : 0;
    if (!m_enabled || workers == 0) {
        PoolExecution execution(this);
        body(0, count);
        return;
    }

    if (minPerThread == 0) minPerThread = 1;
    std::size_t maxChunks = workers + 1;                         // + вызывающий поток
    std::size_t wanted = 1 + (count - 1) / minPerThread;
    std::size_t chunks = std::min(maxChunks, std::max<std::size_t>(1, wanted));
    if (chunks <= 1) {
        PoolExecution execution(this);
        body(0, count);
        return;
    }

    const std::size_t per = count / chunks;
    const std::size_t remainder = count % chunks;
    const auto boundary = [per, remainder](std::size_t chunk) {
        return chunk * per + std::min(chunk, remainder);
    };
    std::vector<std::future<void>> futs;
    futs.reserve(chunks - 1);
    std::exception_ptr firstError;
    try {
        for (std::size_t c = 1; c < chunks; ++c) {
            const std::size_t begin = boundary(c);
            const std::size_t end = boundary(c + 1);
            // body живёт весь вызов: ниже ждём все futures даже при исключении.
            futs.push_back(m_impl->Submit([&body, begin, end, context] {
                EngineContextBinding taskBinding(context);
                body(begin, end);
            }));
        }
    } catch (...) {
        // Уже отправленные задачи держат body по ссылке: дожидаемся их
        // даже при отказе выделения памяти для следующей задачи.
        firstError = std::current_exception();
    }

    // Chunk-0 исполняет вызывающий поток. Ловим его исключение, но всё равно
    // дожидаемся воркеров, иначе они бы держали висячую ссылку на body.
    try {
        PoolExecution execution(this);
        if (!firstError) body(0, boundary(1));
    } catch (...) {
        firstError = std::current_exception();
    }
    for (std::future<void>& f : futs) {
        try {
            f.get(); // пробрасывает исключение своего подотрезка
        } catch (...) {
            if (!firstError) firstError = std::current_exception();
        }
    }
    if (firstError) std::rethrow_exception(firstError);
}

void JobSystem::Dispatch(const std::vector<std::function<void()>>& tasks) {
    if (tasks.empty()) return;
    if (!m_acceptingWork) throw std::logic_error("JobSystem::Dispatch: session stopped");
    EngineContext* context = m_owner ? m_owner : EngineContext::CurrentOrNull();
    EngineContextBinding binding(context);
    if (workerPool == this) {
        for (const auto& task : tasks) task();
        return;
    }
    if (m_enabled && !m_impl) Initialize(0);

    const std::size_t workers = m_impl ? m_impl->Workers.size() : 0;
    if (!m_enabled || workers == 0) { // последовательный фолбэк
        PoolExecution execution(this);
        for (const auto& t : tasks) t();
        return;
    }

    std::vector<std::future<void>> futs;
    futs.reserve(tasks.size() - 1);
    std::exception_ptr firstError;
    try {
        for (std::size_t i = 1; i < tasks.size(); ++i)
            futs.push_back(m_impl->Submit([task = tasks[i], context] {
                EngineContextBinding taskBinding(context);
                task();
            }));
    } catch (...) {
        firstError = std::current_exception();
    }

    try {
        PoolExecution execution(this);
        if (!firstError) tasks[0]();
    } catch (...) {
        firstError = std::current_exception();
    }
    for (std::future<void>& f : futs) {
        try {
            f.get();
        } catch (...) {
            if (!firstError) firstError = std::current_exception();
        }
    }
    if (firstError) std::rethrow_exception(firstError);
}

} // namespace sage
