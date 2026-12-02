#include "TestFramework.h"
#include "sage/core/AtomicFile.h"
#include "sage/core/EngineContext.h"
#include "sage/gi/GI.h"
#include "sage/rhi/GraphicsDevice.h"
#include "sage/scene/SceneSerializer.h"
#include "sage/scene/SceneSave.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <random>
#include <stdexcept>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
namespace fs = std::filesystem;
using json = nlohmann::json;

struct Files {
    fs::path Directory;
    std::string Path;
    Files() {
        std::random_device random;
        do {
            Directory = fs::temp_directory_path() /
                ("sage_scene_transaction_" + std::to_string(random()));
        } while (!fs::create_directory(Directory));
        Path = (Directory / "scene.sage").u8string();
    }
    ~Files() { std::error_code ec; fs::remove_all(Directory, ec); }
};

std::string Read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void SetPages(Scene& scene, float value) {
    scene.GI = std::make_shared<sage::gi::GIState>();
    scene.GI->Baked = true;
    for (int i = 0; i < 2; ++i) {
        sage::gi::LightmapPage page;
        page.Size = 4;
        page.Texels.assign(16, glm::vec3(value));
        scene.GI->Pages.push_back(std::move(page));
    }
}

int Calls = 0;
int FailAt = 0;
bool ThrowOnFailure = false;
bool FailingWriter(const std::string& path, const std::string& bytes, std::string& err) {
    if (++Calls == FailAt) {
        // A short write to unpublished storage, as on a full disk. Never touch
        // the published target: this is the WriteFileAtomic writer contract.
        std::ofstream partial(fs::u8path(path + ".partial"), std::ios::binary);
        partial.write(bytes.data(), std::streamsize(bytes.size() / 2));
        partial.close();
        if (ThrowOnFailure) throw std::runtime_error("interrupted writer");
        err = "injected disk full";
        return false;
    }
    return sage::WriteFileAtomic(path, bytes, err);
}

bool RejectedPageWriter(const std::string& path, const std::string& bytes, std::string& err) {
    if (fs::u8path(path).filename() == "page1.hdr")
        fs::create_directory(fs::u8path(path)); // real filesystem replacement rejection
    return sage::WriteFileAtomic(path, bytes, err);
}

struct NullDeviceScope {
    std::unique_ptr<sage::rhi::GraphicsDevice> Device =
        sage::rhi::GraphicsDevice::Create(sage::rhi::Backend::Null);
    sage::rhi::GraphicsDevice* Previous = nullptr;
    NullDeviceScope() {
        try { Previous = &sage::rhi::GraphicsDevice::Get(); }
        catch (const std::runtime_error&) {}
        Device->Init(nullptr);
        sage::rhi::GraphicsDevice::SetCurrent(Device.get());
    }
    ~NullDeviceScope() { sage::rhi::GraphicsDevice::SetCurrent(Previous); }
};
}

TEST(scene_save_load_uses_the_published_lightmap_generation) {
    NullDeviceScope device;
    sage::ScopedEngineContext isolated;
    Files files;
    Scene scene("round trip");
    auto plane = scene.CreateObject("floor");
    plane.Renderer().Ref = MeshRef{MeshRef::Type::Plane, ""};
    plane.Registry()->emplace<GIStaticComponent>(plane.Entity());
    sage::gi::GISettings settings;
    settings.AtlasSize = 64;
    settings.TexelsPerUnit = 1;
    settings.SampleCount = 1;
    settings.Bounces = 0;
    settings.MaxProbeAxis = 2;
    scene.GI = sage::gi::Bake(sage::gi::CollectBakeInput(scene, settings, LightingEnvironment{}));
    CHECK_TRUE(scene.GI->Baked);
    for (float value : {1.0f, 8.0f}) {
        for (auto& page : scene.GI->Pages)
            std::fill(page.Texels.begin(), page.Texels.end(), glm::vec3(value));
        SceneSerializer::Save(scene, files.Path);
        auto loaded = SceneSerializer::Load(files.Path);
        CHECK_TRUE(loaded->GI && loaded->GI->Baked);
        if (!loaded->GI || loaded->GI->Pages.empty()) {
            CHECK_TRUE(false);
            return;
        }
        CHECK_NEAR(loaded->GI->Pages[0].Texels[0].r, value, 0.05f);
    }
}

TEST(scene_save_failures_preserve_json_and_all_previous_pages) {
    Files files;
    Scene scene("old");
    SetPages(scene, 1.0f);
    SceneSerializer::Save(scene, files.Path);
    const std::string oldJson = Read(fs::u8path(files.Path));
    const std::string oldGeneration = json::parse(oldJson)["gi"]["pageGeneration"];
    const fs::path oldDir = files.Directory / fs::u8path(oldGeneration);
    const auto first = Read(oldDir / "page0.hdr");
    const auto second = Read(oldDir / "page1.hdr");
    SetPages(scene, 8.0f);
    // Failure on page 0, page 1 after page 0 was flushed, or JSON commit.
    for (int failAt = 1; failAt <= 3; ++failAt) {
        for (bool interrupted : {false, true}) {
            Calls = 0;
            FailAt = failAt;
            ThrowOnFailure = interrupted;
            bool threw = false;
            try { SceneSerializer::detail::SaveWithWriter(scene, files.Path, FailingWriter); }
            catch (const std::runtime_error&) { threw = true; }
            CHECK_TRUE(threw);
            CHECK_EQ(Calls, failAt);
            CHECK_EQ(Read(fs::u8path(files.Path)), oldJson);
            CHECK_EQ(Read(oldDir / "page0.hdr"), first);
            CHECK_EQ(Read(oldDir / "page1.hdr"), second);
            // All unpublished generation directories were removed.
            int directories = 0;
            for (const auto& entry : fs::directory_iterator(files.Directory))
                if (entry.is_directory()) ++directories;
            CHECK_EQ(directories, 1);
        }
    }
    SceneSerializer::Save(scene, files.Path);
    auto root = json::parse(Read(fs::u8path(files.Path)));
    const std::string next = root["gi"]["pageGeneration"];
    CHECK_TRUE(next != oldGeneration);
    CHECK_TRUE(Read(files.Directory / fs::u8path(next) / "page0.hdr") != first);
    CHECK_EQ(Read(oldDir / "page0.hdr"), first);
}

TEST(scene_save_unpublished_generation_is_invisible) {
    Files files;
    Scene scene("published");
    SetPages(scene, 1.0f);
    SceneSerializer::Save(scene, files.Path);
    const std::string oldJson = Read(fs::u8path(files.Path));
    SetPages(scene, 9.0f);
    // State left by termination after page flush, before JSON publication.
    const auto orphan = sage::gi::SavePages(*scene.GI, files.Path);
    CHECK_TRUE(fs::exists(files.Directory / fs::u8path(orphan) / "page1.hdr"));
    CHECK_EQ(Read(fs::u8path(files.Path)), oldJson);
    CHECK_TRUE(json::parse(oldJson)["gi"]["pageGeneration"] != orphan);
}

TEST(scene_save_real_page_write_failure_preserves_published_scene) {
    Files files;
    Scene scene("page write failure");
    SetPages(scene, 1.0f);
    SceneSerializer::Save(scene, files.Path);
    const auto oldJson = Read(fs::u8path(files.Path));
    SetPages(scene, 2.0f);
    bool threw = false;
    try { SceneSerializer::detail::SaveWithWriter(scene, files.Path, RejectedPageWriter); }
    catch (const std::runtime_error&) { threw = true; }
    CHECK_TRUE(threw);
    CHECK_EQ(Read(fs::u8path(files.Path)), oldJson);
    int directories = 0;
    for (const auto& entry : fs::directory_iterator(files.Directory))
        if (entry.is_directory()) ++directories;
    CHECK_EQ(directories, 1);
}

TEST(scene_save_invalid_later_page_preserves_published_generation) {
    Files files;
    Scene scene("valid");
    SetPages(scene, 1.0f);
    SceneSerializer::Save(scene, files.Path);
    const auto oldJson = Read(fs::u8path(files.Path));
    scene.GI->Pages[1].Texels.clear();
    bool threw = false;
    try { SceneSerializer::Save(scene, files.Path); }
    catch (const std::runtime_error&) { threw = true; }
    CHECK_TRUE(threw);
    CHECK_EQ(Read(fs::u8path(files.Path)), oldJson);
}

TEST(scene_save_baked_state_without_pages_preserves_published_scene) {
    Files files;
    Scene scene("empty bake");
    SetPages(scene, 1.0f);
    SceneSerializer::Save(scene, files.Path);
    const auto oldJson = Read(fs::u8path(files.Path));
    scene.GI->Pages.clear();
    bool threw = false;
    try { SceneSerializer::Save(scene, files.Path); }
    catch (const std::runtime_error&) { threw = true; }
    CHECK_TRUE(threw);
    CHECK_EQ(Read(fs::u8path(files.Path)), oldJson);
}

TEST(scene_save_without_bake_has_no_generation) {
    Files files;
    Scene scene("plain");
    SceneSerializer::Save(scene, files.Path);
    auto loaded = SceneSerializer::Load(files.Path);
    CHECK_FALSE(loaded->GI != nullptr);
    CHECK_FALSE(json::parse(Read(fs::u8path(files.Path))).contains("gi"));
}

TEST(atomic_copy_replaces_existing_binary_file) {
    Files files;
    const std::string source = (files.Directory / "source.png").u8string();
    const std::string image("PNG\0new", 7);
    std::string err;
    CHECK_TRUE(sage::WriteFileAtomic(files.Path, "previous cover", err));
    CHECK_TRUE(sage::WriteFileAtomic(source, image, err));
    CHECK_TRUE(sage::CopyFileAtomic(source, files.Path, err));
    CHECK_EQ(Read(fs::u8path(files.Path)), image);
    CHECK_EQ(Read(fs::u8path(source)), image);
    CHECK_EQ(std::distance(fs::directory_iterator(files.Directory), fs::directory_iterator()), 2);
}

#ifdef _WIN32
TEST(atomic_copy_reports_readonly_destination_and_preserves_old_file) {
    Files files;
    const fs::path target = fs::u8path(files.Path);
    const std::string source = (files.Directory / "new.png").u8string();
    std::string err;
    CHECK_TRUE(sage::WriteFileAtomic(files.Path, "previous cover", err));
    CHECK_TRUE(sage::WriteFileAtomic(source, "new cover", err));
    const BOOL marked = SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_READONLY);
    CHECK_TRUE(marked);
    if (!marked) return;
    CHECK_FALSE(sage::CopyFileAtomic(source, files.Path, err));
    CHECK_TRUE(SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_NORMAL));
    CHECK_TRUE(err.find("MoveFileExW (Win32 5)") != std::string::npos);
    CHECK_TRUE(err.find(files.Path) != std::string::npos);
    CHECK_EQ(Read(target), std::string("previous cover"));
    CHECK_EQ(std::distance(fs::directory_iterator(files.Directory), fs::directory_iterator()), 2);
    CHECK_TRUE(sage::CopyFileAtomic(source, files.Path, err));
    CHECK_EQ(Read(target), std::string("new cover"));
}

TEST(scene_save_real_json_replace_failure_preserves_old_scene) {
    Files files;
    Scene scene("locked target");
    SetPages(scene, 1.0f);
    SceneSerializer::Save(scene, files.Path);
    const auto oldJson = Read(fs::u8path(files.Path));
    const HANDLE lock = CreateFileW(fs::u8path(files.Path).c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK_TRUE(lock != INVALID_HANDLE_VALUE);
    if (lock == INVALID_HANDLE_VALUE) return;
    SetPages(scene, 2.0f);
    bool threw = false;
    try { SceneSerializer::Save(scene, files.Path); }
    catch (const std::runtime_error&) { threw = true; }
    CloseHandle(lock);
    CHECK_TRUE(threw);
    CHECK_EQ(Read(fs::u8path(files.Path)), oldJson);
    int directories = 0;
    for (const auto& entry : fs::directory_iterator(files.Directory))
        if (entry.is_directory()) ++directories;
    CHECK_EQ(directories, 1);
}
#endif
