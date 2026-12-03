#include "TestFramework.h"
#include "sage/assets/AssetDatabase.h"
#include "sage/core/EngineContext.h"
#include "sage/core/JobSystem.h"
#include "sage/core/Profiler.h"
#include "rhi/null/NullDevice.h"
#include "sage/render/ResourceManager.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
struct Projects {
    std::filesystem::path Root;
    Projects() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int attempt = 0; ; ++attempt) {
            Root = std::filesystem::temp_directory_path()
                / ("sage_context_" + std::to_string(stamp) + "_" + std::to_string(attempt));
            if (std::filesystem::create_directory(Root)) break;
        }
        Write("owner", "{\"albedo\":[1,0,0]}");
        Write("other", "{\"albedo\":[0,1,0]}");
    }
    ~Projects() {
        std::error_code error;
        std::filesystem::remove_all(Root, error);
    }
    std::string Dir(const char* name) const { return (Root / name).generic_string(); }
    std::string File(const char* name) const { return (Root / name / "same.sagemat").generic_string(); }
    void Write(const char* name, const char* json) {
        std::filesystem::create_directories(Root / name);
        std::ofstream file(File(name));
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file << json;
    }
};
}

TEST(Project_asset_paths_never_fall_back_to_another_projects_cwd) {
    Projects projects;
    struct RestoreCwd {
        std::filesystem::path Previous = std::filesystem::current_path();
        ~RestoreCwd() { std::filesystem::current_path(Previous); }
    } restore;
    sage::ScopedEngineContext context;
    auto& assets = context->Assets();
    std::filesystem::current_path(projects.Root);
    assets.ScanProject("owner");
    std::filesystem::current_path(projects.Dir("other"));
    const auto ownFile = std::filesystem::path(projects.File("owner"));
    CHECK_TRUE(std::filesystem::equivalent(assets.LocatePath("same.sagemat"), ownFile));
    CHECK_TRUE(std::filesystem::equivalent(assets.LocatePath("./same.sagemat"), ownFile));
    auto material = context->Resources().GetMaterial("same.sagemat");
    CHECK_NEAR(material->Albedo.r, 1.0f, 0.001f);
    CHECK_NEAR(material->Albedo.g, 0.0f, 0.001f);
    // Only the foreign file remains. Neither LocatePath nor Resolve may use it.
    std::filesystem::remove(ownFile);
    assets.Clear();
    assets.ScanProject(projects.Dir("owner"));
    CHECK_TRUE(std::filesystem::path(assets.LocatePath("same.sagemat")) == ownFile);
    CHECK_TRUE(assets.Resolve({}, "same.sagemat").empty());
    CHECK_TRUE(assets.LocatePath("../other/same.sagemat").empty());
    CHECK_TRUE(assets.LocatePath("..\\other\\same.sagemat").empty());
    CHECK_TRUE(assets.Resolve({}, "../other/same.sagemat").empty());
    // An explicit absolute file reference remains supported.
    CHECK_TRUE(assets.LocatePath(projects.File("other")) == projects.File("other"));
    assets.Clear();
    CHECK_TRUE(assets.LocatePath("same.sagemat") == "same.sagemat");
}

TEST(Project_asset_transaction_restores_records_dependencies_and_root) {
    Projects projects;
    sage::AssetDatabase live, saved;
    live.ScanProject(projects.Dir("owner"));
    const std::string ownerRoot = live.ProjectDir();
    const auto guid = live.GuidOf("same.sagemat");
    const auto missing = sage::AssetGuid::Generate();
    live.AddDependency(guid, missing);
    live.NoteBroken(guid, missing, "missing.sagemat");
    saved.SwapProjectState(live);
    CHECK_TRUE(live.Count() == 0 && live.ProjectDir().empty());
    live.ScanProject(projects.Dir("other"));
    const std::string otherRoot = live.ProjectDir();
    CHECK_TRUE(live.GuidOf("same.sagemat") != guid);
    saved.SwapProjectState(live);
    CHECK_TRUE(live.ProjectDir() == ownerRoot);
    CHECK_TRUE(live.Count() == 1 && live.GuidOf("same.sagemat") == guid);
    CHECK_TRUE(live.PathOf(guid) == "same.sagemat");
    CHECK_TRUE(live.Dependencies(guid).size() == 1 && live.Dependencies(guid).front() == missing);
    CHECK_TRUE(live.Dependents(missing).size() == 1 && live.Dependents(missing).front() == guid);
    CHECK_TRUE(live.Broken().size() == 1 && live.Broken().front().Hint == "missing.sagemat");
    CHECK_TRUE(saved.ProjectDir() == otherRoot);
}

TEST(Resources_use_owner_assets_when_another_context_is_current) {
    Projects projects;
    sage::ScopedEngineContext owner;
    owner->Assets().ScanProject(projects.Dir("owner"));
    sage::ScopedEngineContext other;
    other->Assets().ScanProject(projects.Dir("other"));

    auto red = owner->Resources().GetMaterial("same.sagemat");
    auto green = other->Resources().GetMaterial("same.sagemat");
    CHECK_NEAR(red->Albedo.r, 1.0f, 0.001f);
    CHECK_NEAR(red->Albedo.g, 0.0f, 0.001f);
    CHECK_NEAR(green->Albedo.g, 1.0f, 0.001f);
    CHECK_TRUE(red != green);
    // Relative and absolute references must share the owner's cache entry.
    CHECK_TRUE(owner->Resources().GetMaterial(projects.File("owner")) == red);

    projects.Write("owner", "{\"albedo\":[0,0,1]}");
    CHECK_TRUE(owner->Resources().ReloadMaterial("same.sagemat") == red);
    CHECK_NEAR(red->Albedo.b, 1.0f, 0.001f);
    CHECK_NEAR(green->Albedo.g, 1.0f, 0.001f);
    CHECK_TRUE(sage::EngineContext::CurrentOrNull() == &other.Get());
}

TEST(Resources_with_explicit_assets_work_without_current_context) {
    Projects projects;
    sage::AssetDatabase assets;
    assets.ScanProject(projects.Dir("owner"));
    sage::EngineContextBinding unbound(nullptr);
    ResourceManager resources(assets);
    auto material = resources.GetMaterial("same.sagemat");
    CHECK_NEAR(material->Albedo.r, 1.0f, 0.001f);
    CHECK_TRUE(resources.GetMaterial(projects.File("owner")) == material);
    resources.Clear();
    resources.Clear();
    CHECK_EQ(resources.GetStats().Materials, 0u);
    CHECK_TRUE(sage::EngineContext::CurrentOrNull() == nullptr);
}

TEST(Resources_default_constructor_preserves_legacy_routing) {
    Projects projects;
    sage::ScopedEngineContext context;
    context->Assets().ScanProject(projects.Dir("owner"));
    ResourceManager resources;
    CHECK_NEAR(resources.GetMaterial("same.sagemat")->Albedo.r, 1.0f, 0.001f);
    CHECK_TRUE(&ResourceManager::Instance() == &context->Resources());
}

TEST(Contexts_do_not_leak_resources_or_jobs_across_sequential_scopes) {
    auto* previous = sage::EngineContext::CurrentOrNull();
    for (int cycle = 0; cycle < 3; ++cycle) {
        {
            sage::ScopedEngineContext context;
            CHECK_EQ(context->Resources().GetStats().Materials, 0u);
            CHECK_EQ(context->Jobs().WorkerCount(), 0);
            CHECK_TRUE(context->Jobs().Enabled());
            CHECK_TRUE(context->Device() == nullptr);
            context->Resources().MakeMaterial("ephemeral");
            context->Jobs().Initialize(1);
            context->Jobs().Dispatch({[] {}, [] {}});
        }
        CHECK_TRUE(sage::EngineContext::CurrentOrNull() == previous);
    }
}

TEST(Context_exception_unwind_restores_outer_resources_and_jobs) {
    sage::ScopedEngineContext outer;
    auto material = outer->Resources().MakeMaterial("outer");
    outer->Jobs().Initialize(1);
    bool caught = false;
    try {
        sage::ScopedEngineContext inner;
        inner->Resources().MakeMaterial("inner");
        inner->Jobs().Initialize(1);
        throw std::runtime_error("context-unwind");
    } catch (const std::runtime_error&) { caught = true; }
    CHECK_TRUE(caught);
    CHECK_TRUE(sage::EngineContext::CurrentOrNull() == &outer.Get());
    CHECK_TRUE(outer->Resources().MakeMaterial("outer") == material);
    CHECK_EQ(outer->Jobs().WorkerCount(), 1);
}

TEST(Context_quiesce_rejects_work_before_resource_release) {
    sage::ScopedEngineContext context;
    auto& jobs = context->Jobs();
    auto& resources = context->Resources();
    jobs.Initialize(1);
    auto material = resources.MakeMaterial("retained-until-release");
    context->Quiesce();
    context->Quiesce();
    CHECK_EQ(jobs.WorkerCount(), 0);
    CHECK_TRUE(!jobs.AcceptingWork());
    CHECK_TRUE(!resources.AcceptingAsyncWork());
    CHECK_EQ(resources.GetStats().PendingAsync, 0u);
    CHECK_EQ(resources.GetStats().Materials, 1u);
    int called = 0;
    bool dispatchRejected = false, parallelRejected = false, initRejected = false;
    jobs.SetEnabled(true);
    try { jobs.Dispatch({[&] { ++called; }}); }
    catch (const std::logic_error&) { dispatchRejected = true; }
    try { jobs.ParallelFor(1, [&](size_t, size_t) { ++called; }); }
    catch (const std::logic_error&) { parallelRejected = true; }
    try { jobs.Initialize(1); }
    catch (const std::logic_error&) { initRejected = true; }
    CHECK_TRUE(dispatchRejected && parallelRejected && initRejected);
    CHECK_EQ(called, 0);
    CHECK_TRUE(resources.GetTextureAsync("not-opened.png") == nullptr);
    CHECK_EQ(resources.PumpAsyncUploads(), 0);
    resources.Clear();
    resources.ForgetProjectAssets();
    CHECK_TRUE(!resources.AcceptingAsyncWork());
    context->ReleaseGpuResources();
    CHECK_EQ(resources.GetStats().Materials, 0u);
}

TEST(Job_quiesce_from_task_is_rejected_without_closing_admission) {
    sage::ScopedEngineContext context;
    auto& jobs = context->Jobs();
    jobs.SetEnabled(false);
    bool rejected = false;
    jobs.Dispatch({[&] {
        try { jobs.Quiesce(); }
        catch (const std::logic_error&) { rejected = true; }
    }});
    CHECK_TRUE(rejected);
    CHECK_TRUE(jobs.AcceptingWork());
}

TEST(Profiler_shutdown_releases_queries_and_resets_sequential_sessions) {
    struct Device : sage::rhi::NullDevice {
        unsigned Created = 0, Destroyed = 0;
        bool SupportsGpuTimers() const override { return true; }
        sage::rhi::QueryHandle CreateTimestampQuery() override { return {++Created}; }
        void DestroyTimestampQuery(sage::rhi::QueryHandle) override { ++Destroyed; }
        bool TimestampReady(sage::rhi::QueryHandle) override { return true; }
        unsigned long long TimestampNs(sage::rhi::QueryHandle q) override { return q.Value * 100; }
    };
    for (int session = 0; session < 2; ++session) {
        Device device;
        sage::rhi::GraphicsDevice::SetCurrent(&device);
        sage::profile::SetEnabled(true);
        for (int frame = 0; frame < 5; ++frame) {
            sage::profile::BeginFrame();
            sage::profile::Push("session");
            sage::profile::Pop();
            sage::profile::EndFrame();
        }
        CHECK_TRUE(device.Created > 0);
        sage::profile::SetEnabled(false);
        sage::profile::Shutdown(device);
        CHECK_EQ(device.Created, device.Destroyed);
        CHECK_TRUE(!sage::profile::Enabled());
        CHECK_TRUE(sage::profile::Frame().empty());
        CHECK_EQ(sage::profile::FrameCpuMs(), 0.0);
        sage::profile::Shutdown(device);
        CHECK_EQ(device.Created, device.Destroyed);
        sage::rhi::GraphicsDevice::SetCurrent(nullptr);
    }
}
