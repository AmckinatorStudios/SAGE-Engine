#include "TestFramework.h"
#include "PluginManager.h"
#include "sage/core/JobSystem.h"
#include <atomic>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace {
std::filesystem::path fixture;
std::filesystem::path secondFixture;
struct Context final : EditorPluginContext {
    bool FailLoad = false;
    bool FailUnload = false;
    bool FailName = false;
    bool FailCallbacks = false;
    int ExceptionsDestroyed = 0;
    int LoadFailures = 0;
    int Destroyed = 0;
    int Unloaded = 0;
    std::string Order;
    void Log(const char*) override {
        if (FailLoad) throw std::runtime_error("load");
        if (LoadFailures > 0) { --LoadFailures; throw std::runtime_error("load-once"); }
    }
    const char* SelectedEntityName() const override {
        return FailName ? "name-throw" : (FailCallbacks ? "callback-throw" : (FailUnload ? "throw" : ""));
    }
    void SetStatusMessage(const char* message) override {
        if (std::string(message) == "exception") ++ExceptionsDestroyed;
        else if (std::string(message) == "destroy") ++Destroyed;
        else { ++Unloaded; Order += message; }
    }
};
static_assert(!std::is_copy_constructible_v<PluginManager>);
static_assert(!std::is_move_constructible_v<PluginManager>);
}

TEST(Plugin_partial_load_rolls_back_before_destroy_and_can_retry) {
    Context context;
    PluginManager manager;
    context.FailLoad = true;
    bool caught = false;
    try { manager.LoadOne(fixture, context); }
    catch (const std::runtime_error&) { caught = true; }
    CHECK_TRUE(caught);
    CHECK_EQ(manager.Count(), 0u);
    CHECK_EQ(context.Unloaded, 1);
    CHECK_EQ(context.Destroyed, 1);
    context.FailLoad = false;
    CHECK_TRUE(manager.LoadOne(fixture, context));
    CHECK_EQ(manager.Count(), 1u);
    manager.UnloadOne(fixture);
    CHECK_EQ(context.Unloaded, 2);
    CHECK_EQ(context.Destroyed, 2);
    CHECK_EQ(manager.Count(), 0u);
}

TEST(Plugin_throwing_unload_still_destroys_and_unloads_all_in_reverse_order) {
    Context context;
    context.FailUnload = true;
    {
        PluginManager manager;
        CHECK_TRUE(manager.LoadOne(fixture, context));
        CHECK_TRUE(manager.LoadOne(secondFixture, context));
        manager.UnloadAll();
        CHECK_EQ(manager.Count(), 0u);
        CHECK_EQ(context.Destroyed, 2);
        CHECK_TRUE(context.Order == "21");
        manager.UnloadAll();
        CHECK_EQ(context.Destroyed, 2);
    }
    CHECK_EQ(context.Unloaded, 2);
}

TEST(JobSystem_rejects_shutdown_and_reinitialize_from_worker) {
    sage::JobSystem jobs;
    jobs.Initialize(1);
    std::atomic<int> caught{0};
    auto invalidControl = [&] {
        try { jobs.Shutdown(); } catch (const std::logic_error&) { ++caught; }
        try { jobs.Initialize(2); } catch (const std::logic_error&) { ++caught; }
    };
    jobs.Dispatch({invalidControl, invalidControl});
    CHECK_EQ(caught.load(), 4);
    jobs.SetEnabled(false);
    jobs.Dispatch({invalidControl});
    CHECK_EQ(caught.load(), 6);
    jobs.SetEnabled(true);
    CHECK_EQ(jobs.WorkerCount(), 1);
    jobs.Shutdown();
    CHECK_EQ(jobs.WorkerCount(), 0);
}

TEST(Plugin_destructor_continues_after_throwing_unload) {
    Context context;
    context.FailUnload = true;
    {
        PluginManager manager;
        CHECK_TRUE(manager.LoadOne(fixture, context));
    }
    CHECK_EQ(context.Unloaded, 1);
    CHECK_EQ(context.Destroyed, 1);
}

TEST(Plugin_failure_after_onload_still_rolls_back) {
    Context context;
    context.FailName = true;
    PluginManager manager;
    bool caught = false;
    try { manager.LoadOne(fixture, context); }
    catch (const std::runtime_error&) { caught = true; }
    CHECK_TRUE(caught);
    CHECK_EQ(manager.Count(), 0u);
    CHECK_EQ(context.Unloaded, 1);
    CHECK_EQ(context.Destroyed, 1);
}

TEST(Plugin_loadall_continues_after_one_failed_module) {
    Context context;
    context.LoadFailures = 1;
    PluginManager manager;
    manager.LoadAll(fixture.parent_path(), context, [](const auto& path) {
        return path == fixture || path == secondFixture;
    });
    CHECK_EQ(manager.Count(), 1u);
    CHECK_EQ(context.Unloaded, 1);
    CHECK_EQ(context.Destroyed, 1);
    manager.UnloadAll();
    CHECK_EQ(context.Unloaded, 2);
    CHECK_EQ(context.Destroyed, 2);
}

TEST(Plugin_callback_exception_dies_before_manager_unloads_the_module) {
    for (int method = 0; method < 3; ++method) {
        Context context;
        bool caught = false;
        try {
            PluginManager manager;
            CHECK_TRUE(manager.LoadOne(fixture, context));
            context.FailCallbacks = method != 2;
            context.FailName = method == 2;
            if (method == 0) manager.UpdateAll(0.01f);
            else if (method == 1) manager.ImGuiAll();
            else manager.NameOf(fixture);
        } catch (const std::runtime_error&) { caught = true; }
        CHECK_TRUE(caught);
        CHECK_TRUE(context.ExceptionsDestroyed > 0);
        CHECK_EQ(context.Destroyed, 1);
        CHECK_EQ(context.Unloaded, 1);
    }
}

TEST(JobSystem_nested_dispatch_and_parallel_for_recover_after_exception) {
    sage::JobSystem jobs;
    jobs.Initialize(1);
    std::atomic<int> count{0};
    jobs.Dispatch({[] {}, [&] {
        jobs.Dispatch({[&] { ++count; }, [&] { ++count; }});
        jobs.ParallelFor(10, [&](std::size_t begin, std::size_t end) {
            count.fetch_add(static_cast<int>(end - begin));
        }, 1);
    }});
    CHECK_EQ(count.load(), 12);
    bool caught = false;
    try {
        jobs.Dispatch({[] {}, [&] {
            jobs.Dispatch({[] { throw std::runtime_error("nested"); }, [] {}});
        }});
    } catch (const std::runtime_error&) { caught = true; }
    CHECK_TRUE(caught);
    jobs.Dispatch({[&] { ++count; }, [&] { ++count; }});
    CHECK_EQ(count.load(), 14);
}

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    fixture = argv[1];
    secondFixture = argv[2];
    return sagetest::RunAll();
}
