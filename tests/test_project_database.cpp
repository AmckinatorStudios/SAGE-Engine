#include "TestFramework.h"
#include "../editor/src/ProjectLauncher/ProjectDatabase.h"
#include "sage/core/Paths.h"
#include <chrono>
#include <atomic>
#include <thread>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

// Translation is irrelevant to persistence; keep the test independent of ImGui.
namespace sage::editor { const char* T(const char* key) { return key; } }

namespace {
namespace fs = std::filesystem;
struct Sandbox {
    fs::path root = fs::temp_directory_path() / ("sage-launcher-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::string previous = sage::EnvString("XDG_CONFIG_HOME");
    Sandbox() {
        fs::create_directories(root);
#ifdef _WIN32
        _wputenv_s(L"XDG_CONFIG_HOME", root.c_str());
#else
        setenv("XDG_CONFIG_HOME", root.c_str(), 1);
#endif
    }
    ~Sandbox() {
#ifdef _WIN32
        _wputenv_s(L"XDG_CONFIG_HOME", sage::PathFromUtf8(previous).c_str());
#else
        if (previous.empty()) unsetenv("XDG_CONFIG_HOME");
        else setenv("XDG_CONFIG_HOME", previous.c_str(), 1);
#endif
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};
}

TEST(Launcher_unavailable_folders_remain_until_explicitly_forgotten) {
    Sandbox sandbox;
    using Sage::Launcher::ProjectDatabase;
    const auto project = sandbox.root / sage::PathFromUtf8(u8"Проект");
    fs::create_directories(project);
    std::ofstream(project / "project.sageproj") << R"({"name":"Test"})";
    ProjectDatabase db;
    std::string err;
    CHECK_TRUE(db.Import(project, err));
    fs::create_directories(sage::ConfigDir());
    nlohmann::json legacy;
    legacy["recent"] = {sage::PathToUtf8(project)};
    std::ofstream(sage::ConfigDir() / "recent_projects.json") << legacy.dump();
    fs::remove_all(project);
    db.Load();
    CHECK_TRUE(db.All().size() == 1 && db.All()[0].Missing);
    ProjectDatabase restarted;
    restarted.Load();
    CHECK_TRUE(restarted.All().size() == 1 && restarted.All()[0].Missing);
    nlohmann::json stored;
    std::ifstream(sage::ConfigDir() / "projects.json") >> stored;
    CHECK_TRUE(stored["projects"].size() == 1);

    fs::create_directories(project);
    std::ofstream(project / "project.sageproj") << R"({"name":"Test"})";
    CHECK_TRUE(db.Import(project, err));
    db.Forget(sage::PathToUtf8(project));
    restarted.Load();
    CHECK_TRUE(restarted.Empty());
    CHECK_TRUE(fs::exists(project));
    CHECK_TRUE(db.Import(project, err));
    fs::remove_all(project);
    CHECK_TRUE(db.DeleteFromDisk(sage::PathToUtf8(project), {}, err));
    restarted.Load();
    CHECK_TRUE(restarted.Empty());
}

TEST(Launcher_duplicate_gets_independent_save_identity) {
    Sandbox sandbox;
    const auto project = sandbox.root / "source";
    fs::create_directories(project);
    const std::string original = "0123456789abcdef0123456789abcdef";
    std::ofstream(project / "project.sageproj") << nlohmann::json{{"name", "Test"}, {"saveId", original}};
    Sage::Launcher::ProjectDatabase db;
    std::string error, copy;
    CHECK_TRUE(db.Duplicate(sage::PathToUtf8(project), "copy", error, &copy));
    nlohmann::json descriptor;
    std::ifstream(sandbox.root / "copy" / "project.sageproj") >> descriptor;
    CHECK_TRUE(descriptor.value("saveId", std::string()) != original);
    CHECK_TRUE(descriptor.value("saveId", std::string()).size() == 32);
}

TEST(Launcher_cannot_delete_open_project_or_its_parent) {
    Sandbox sandbox;
    using Sage::Launcher::ProjectDatabase;
    const auto parent = sandbox.root / "parent";
    const auto active = parent / "active";
    const auto other = sandbox.root / "other";
    for (const auto& dir : {parent, active, other}) {
        fs::create_directories(dir);
        std::ofstream(dir / "project.sageproj") << R"({"name":"Test"})";
    }
    ProjectDatabase db;
    std::string error;
    CHECK_TRUE(db.Import(active, error));
    CHECK_FALSE(db.DeleteFromDisk(sage::PathToUtf8(active / "."), active, error));
    CHECK_FALSE(db.DeleteFromDisk(sage::PathToUtf8(parent), active, error));
    CHECK_TRUE(fs::exists(active / "project.sageproj"));
    CHECK_TRUE(db.Find(sage::PathToUtf8(active)) != nullptr);
#ifdef _WIN32
    const auto alias = parent / "ACTIVE";
    CHECK_FALSE(db.DeleteFromDisk(sage::PathToUtf8(alias), active, error));
#endif
    // A directory alias must not bypass protection (where links are permitted).
    std::error_code ec;
    const auto link = sandbox.root / "alias";
    fs::create_directory_symlink(parent, link, ec);
    if (!ec) CHECK_FALSE(db.DeleteFromDisk(sage::PathToUtf8(link), active, error));
    CHECK_TRUE(db.DeleteFromDisk(sage::PathToUtf8(other), active, error));
    CHECK_FALSE(fs::exists(other));
    // A different open project no longer protects the previous one.
    CHECK_TRUE(db.DeleteFromDisk(sage::PathToUtf8(active), sandbox.root / "different", error));
    CHECK_FALSE(fs::exists(active));
}

TEST(Launcher_rename_commits_descriptor_before_refresh_and_preserves_metadata) {
    Sandbox sandbox;
    const auto project = sandbox.root / sage::PathFromUtf8(u8"Проект");
    fs::create_directories(project);
    const auto file = project / "project.sageproj";
    const nlohmann::json original = {{"name", "Original"}, {"custom", {1, 2, 3}},
                                   {"saveId", "0123456789abcdef0123456789abcdef"}};
    std::ofstream(file) << original.dump();
    Sage::Launcher::ProjectDatabase db;
    std::string error;
    const std::string path = sage::PathToUtf8(project);
    CHECK_TRUE(db.Import(project, error));
#ifdef _WIN32
    // Deny replacement while permitting the descriptor read: commit must fail
    // without truncating it or updating the launcher's cached name.
    const HANDLE locked = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK_TRUE(locked != INVALID_HANDLE_VALUE);
    if (locked != INVALID_HANDLE_VALUE) {
        CHECK_FALSE(db.Rename(path, "Cannot commit", error));
        CloseHandle(locked);
        nlohmann::json unchanged;
        std::ifstream(file) >> unchanged;
        CHECK_TRUE(unchanged == original);
        CHECK_TRUE(db.Find(path) && db.Find(path)->Name == "Original" && !db.Find(path)->Missing);
        for (const auto& entry : fs::directory_iterator(project)) CHECK_TRUE(entry.path() == file);
    }
#endif
    const std::string name = u8"Новое имя";
    CHECK_TRUE(db.Rename(path, name, error));
    nlohmann::json stored;
    std::ifstream(file) >> stored;
    auto expected = original;
    expected["name"] = name;
    CHECK_TRUE(stored == expected);
    CHECK_TRUE(db.Find(path) && db.Find(path)->Name == name && !db.Find(path)->Missing);
    Sage::Launcher::ProjectDatabase restarted;
    restarted.Load();
    CHECK_TRUE(restarted.Find(path) && restarted.Find(path)->Name == name && !restarted.Find(path)->Missing);
    std::ofstream(file) << "[]";
    CHECK_FALSE(db.Rename(path, "Invalid", error));
    std::ifstream(file) >> stored;
    CHECK_TRUE(stored.is_array());
}

TEST(Launcher_invalid_descriptor_types_do_not_abort_loading_or_mutate_entries) {
    Sandbox sandbox;
    using Sage::Launcher::ProjectDatabase;
    using Sage::Launcher::ProjectEntry;
    using json = nlohmann::json;
    const auto bad = sandbox.root / "bad";
    const auto good = sandbox.root / "good";
    for (const auto& dir : {bad, good}) {
        fs::create_directories(dir);
        std::ofstream(dir / "project.sageproj") << R"({"name":"Valid"})";
    }
    ProjectDatabase db;
    std::string error;
    CHECK_TRUE(db.Import(bad, error));
    CHECK_TRUE(db.Import(good, error));
    const std::vector<json> wrongTypes = {
        {{"name", 123}}, {{"name", nullptr}}, {{"name", true}}, {{"name", json::array()}},
        {{"description", 123}}, {{"type", json::object()}}, {{"engine_version", false}},
        {{"name", "Partially parsed"}, {"created", "yesterday"}}, {{"created", 1.5}},
        {{"created", std::numeric_limits<std::uint64_t>::max()}}, json::array(), json(42), json(nullptr)
    };
    for (const auto& descriptor : wrongTypes) {
        std::ofstream(bad / "project.sageproj") << descriptor.dump();
        ProjectEntry out;
        out.Name = "Unchanged";
        out.Description = "Keep this";
        out.Opened = 123;
        CHECK_FALSE(ProjectDatabase::ReadDescriptor(bad, out));
        CHECK_TRUE(out.Name == "Unchanged" && out.Description == "Keep this" && out.Opened == 123);
        CHECK_FALSE(ProjectDatabase::IsProject(bad));
        CHECK_FALSE(db.Import(bad, error));
        db.Refresh(sage::PathToUtf8(bad));
        CHECK_TRUE(db.Find(sage::PathToUtf8(bad)) && db.Find(sage::PathToUtf8(bad))->Missing);
        ProjectDatabase restarted;
        restarted.Load();
        CHECK_TRUE(restarted.All().size() == 2);
        CHECK_TRUE(restarted.Find(sage::PathToUtf8(good)) && !restarted.Find(sage::PathToUtf8(good))->Missing);
    }
    // A malformed database entry must not drop valid entries after it either.
    json list = {json{{"path", 123}}, json{{"path", sage::PathToUtf8(bad)}, {"opened", "wrong"}},
                 json{{"path", sage::PathToUtf8(bad)}, {"opened", std::numeric_limits<std::uint64_t>::max()}},
                 json{{"path", sage::PathToUtf8(good)}, {"opened", 42}}};
    std::ofstream(sage::ConfigDir() / "projects.json") << json{{"projects", list}};
    ProjectDatabase restarted;
    restarted.Load();
    CHECK_TRUE(restarted.All().size() == 1);
    CHECK_TRUE(restarted.Find(sage::PathToUtf8(good)) && restarted.Find(sage::PathToUtf8(good))->Opened == 42);
}

TEST(Launcher_stale_instances_apply_only_explicit_operations) {
    Sandbox sandbox;
    using Sage::Launcher::ProjectDatabase;
    const auto a = sandbox.root / "a", b = sandbox.root / "b", c = sandbox.root / "c";
    for (const auto& dir : {a, b, c}) {
        fs::create_directories(dir);
        std::ofstream(dir / "project.sageproj") << R"({"name":"Test"})";
    }
    std::string error;
    ProjectDatabase first;
    CHECK_TRUE(first.Import(a, error));
    CHECK_TRUE(first.Import(b, error));
    ProjectDatabase stale;
    stale.Load();
    first.Forget(sage::PathToUtf8(a));
    first.Touch(sage::PathToUtf8(b));
    const auto opened = first.Find(sage::PathToUtf8(b))->Opened;
    CHECK_TRUE(first.Import(c, error));
    stale.Save();
    CHECK_TRUE(stale.Import(b, error));
    ProjectDatabase timestampCheck;
    timestampCheck.Load();
    CHECK_TRUE(timestampCheck.Find(sage::PathToUtf8(b))->Opened == opened);
    stale.Forget(sage::PathToUtf8(b));
    ProjectDatabase loaded;
    loaded.Load();
    CHECK_TRUE(!loaded.Find(sage::PathToUtf8(a)));
    CHECK_TRUE(!loaded.Find(sage::PathToUtf8(b)));
    CHECK_TRUE(loaded.Find(sage::PathToUtf8(c)));
    // Explicit re-import is allowed even when a stale UI still has this row.
    CHECK_TRUE(stale.Import(a, error));
    loaded.Load();
    CHECK_TRUE(loaded.Find(sage::PathToUtf8(a)));
    first.Touch(sage::PathToUtf8(b));
    stale.Touch(sage::PathToUtf8(a));
    loaded.Load();
    CHECK_TRUE(loaded.All().size() == 3);
    CHECK_TRUE(loaded.Find(sage::PathToUtf8(b))->Opened >= opened);
    CHECK_TRUE(loaded.Find(sage::PathToUtf8(c)));
    // Forget must also work for a row absent from this instance's cache.
    stale.Forget(sage::PathToUtf8(c));
    loaded.Load();
    CHECK_TRUE(!loaded.Find(sage::PathToUtf8(c)));
}

#ifdef _WIN32
TEST(Launcher_concurrent_writers_preserve_each_others_imports) {
    Sandbox sandbox;
    using Sage::Launcher::ProjectDatabase;
    constexpr int count = 8;
    std::vector<fs::path> projects;
    for (int i = 0; i < count; ++i) {
        projects.push_back(sandbox.root / std::to_string(i));
        fs::create_directories(projects.back());
        std::ofstream(projects.back() / "project.sageproj") << R"({"name":"Test"})";
    }
    std::atomic<int> ready{0};
    std::atomic<bool> start{false};
    std::vector<std::thread> writers;
    std::vector<int> success(count);
    for (int i = 0; i < count; ++i) writers.emplace_back([&, i] {
        ProjectDatabase db;
        db.Load();
        ++ready;
        while (!start.load()) std::this_thread::yield();
        std::string error;
        success[i] = db.Import(projects[i], error);
    });
    while (ready.load() != count) std::this_thread::yield();
    start = true;
    for (auto& writer : writers) writer.join();
    ProjectDatabase loaded;
    loaded.Load();
    CHECK_TRUE(loaded.All().size() == count);
    for (int i = 0; i < count; ++i) {
        CHECK_TRUE(success[i]);
        CHECK_TRUE(loaded.Find(sage::PathToUtf8(projects[i])));
    }
}
#endif

TEST(Launcher_offline_paths_survive_other_history_changes_and_recover) {
    Sandbox sandbox;
    using Sage::Launcher::ProjectDatabase;
    const auto drive = sandbox.root / "offline-drive";
    const auto project = drive / "project";
    fs::create_directories(project);
    std::ofstream(project / "project.sageproj") << R"({"name":"Recovered"})";
    ProjectDatabase db;
    std::string error;
    CHECK_TRUE(db.Import(project, error));
    db.Touch(sage::PathToUtf8(project));
    const auto opened = db.Find(sage::PathToUtf8(project))->Opened;
    // Disconnect the whole ancestor, so exists() returns false without error.
    fs::rename(drive, sandbox.root / "disconnected");
    db.Load();
    CHECK_TRUE(db.Find(sage::PathToUtf8(project)) && db.Find(sage::PathToUtf8(project))->Missing);
    db.Touch(sage::PathToUtf8(sandbox.root / "another"));
    ProjectDatabase restarted;
    restarted.Load();
    CHECK_TRUE(restarted.Find(sage::PathToUtf8(project)));
    CHECK_TRUE(restarted.Find(sage::PathToUtf8(project))->Opened == opened);
    fs::rename(sandbox.root / "disconnected", drive);
    restarted.Load();
    CHECK_TRUE(restarted.Find(sage::PathToUtf8(project)) && !restarted.Find(sage::PathToUtf8(project))->Missing);
    CHECK_TRUE(restarted.Find(sage::PathToUtf8(project))->Name == "Recovered");
}

#ifdef _WIN32
TEST(Launcher_failed_save_retries_operations_against_latest_history) {
    Sandbox sandbox;
    using Sage::Launcher::ProjectDatabase;
    const auto a = sandbox.root / "a", b = sandbox.root / "b";
    for (const auto& dir : {a, b}) {
        fs::create_directories(dir);
        std::ofstream(dir / "project.sageproj") << R"({"name":"Test"})";
    }
    ProjectDatabase first;
    std::string error;
    CHECK_TRUE(first.Import(a, error));
    const HANDLE file = CreateFileW(ProjectDatabase::StorageFile().c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK_TRUE(file != INVALID_HANDLE_VALUE);
    if (file == INVALID_HANDLE_VALUE) return;
    first.Forget(sage::PathToUtf8(a));
    CloseHandle(file);
    ProjectDatabase other;
    other.Load();
    CHECK_TRUE(other.Find(sage::PathToUtf8(a)));
    CHECK_TRUE(other.Import(b, error));
    first.Save();
    other.Load();
    CHECK_TRUE(!other.Find(sage::PathToUtf8(a)));
    CHECK_TRUE(other.Find(sage::PathToUtf8(b)));
}
#endif
