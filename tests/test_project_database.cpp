#include "TestFramework.h"
#include "../editor/src/ProjectLauncher/ProjectDatabase.h"
#include "sage/core/Paths.h"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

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

TEST(Launcher_deleted_folders_and_empty_list_survive_restart) {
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
    CHECK_TRUE(db.Empty());
    ProjectDatabase restarted;
    restarted.Load();
    CHECK_TRUE(restarted.Empty());
    nlohmann::json stored;
    std::ifstream(sage::ConfigDir() / "projects.json") >> stored;
    CHECK_TRUE(stored["projects"].empty());

    fs::create_directories(project);
    std::ofstream(project / "project.sageproj") << R"({"name":"Test"})";
    CHECK_TRUE(db.Import(project, err));
    db.Forget(sage::PathToUtf8(project));
    restarted.Load();
    CHECK_TRUE(restarted.Empty());
    CHECK_TRUE(fs::exists(project));
    CHECK_TRUE(db.Import(project, err));
    fs::remove_all(project);
    CHECK_TRUE(db.DeleteFromDisk(sage::PathToUtf8(project), err));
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
