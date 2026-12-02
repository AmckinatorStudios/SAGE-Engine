#include "TestFramework.h"
#include "sage/core/EngineContext.h"
#include "sage/core/JobSystem.h"
#include <atomic>
#include <stdexcept>
#include <thread>

TEST(Context_binding_is_thread_local_and_restores_after_exception) {
    sage::EngineContext* outer = sage::EngineContext::CurrentOrNull();
    sage::ScopedEngineContext inner;
    auto* expected = &inner.Get();
    std::atomic<bool> isolated{false};
    std::thread thread([&] {
        isolated = sage::EngineContext::CurrentOrNull() == nullptr;
        sage::EngineContextBinding binding(expected);
        isolated = isolated && sage::EngineContext::CurrentOrNull() == expected;
    });
    thread.join();
    CHECK_TRUE(isolated.load());
    CHECK_TRUE(sage::EngineContext::CurrentOrNull() == expected);
    try {
        sage::EngineContextBinding binding(outer);
        throw std::runtime_error("binding");
    } catch (const std::runtime_error&) {}
    CHECK_TRUE(sage::EngineContext::CurrentOrNull() == expected);
}

TEST(JobSystem_uses_owner_context_even_when_another_is_current) {
    sage::ScopedEngineContext owner;
    auto& jobs = owner->Jobs();
    jobs.Initialize(1);
    sage::ScopedEngineContext other;
    std::atomic<int> correct{0};
    auto task = [&] {
        if (sage::EngineContext::CurrentOrNull() == &owner.Get()
            && &sage::JobSystem::Get() == &jobs) ++correct;
    };
    jobs.Dispatch({task, task});
    CHECK_EQ(correct.load(), 2);
    jobs.ParallelFor(2, [&](std::size_t, std::size_t) { task(); }, 1);
    CHECK_EQ(correct.load(), 4);
    CHECK_TRUE(sage::EngineContext::CurrentOrNull() == &other.Get());
    try {
        jobs.Dispatch({[] {}, [&] { task(); throw std::runtime_error("owner"); }});
    } catch (const std::runtime_error&) {}
    CHECK_EQ(correct.load(), 5);
    CHECK_TRUE(sage::EngineContext::CurrentOrNull() == &other.Get());
}
