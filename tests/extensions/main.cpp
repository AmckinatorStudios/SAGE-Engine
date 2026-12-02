#include "ProbeAPI.h"
#include "TestFramework.h"
#include "sage/core/EngineContext.h"
#include "sage/scene/Prefab.h"
#include "sage/scene/Scene.h"
#include "sage/scene/SceneSerializer.h"
#include <cstring>
#include <stdexcept>
#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {
std::string modulePath;
int unloaded = 0, callbackDeaths = 0, componentDeaths = 0;
bool reenter = false;
void Notify(const char* event) {
    if (std::strcmp(event, "module-unloaded") == 0) ++unloaded;
    else if (std::strcmp(event, "callbacks-destroyed") == 0) {
        ++callbackDeaths;
        if (reenter) (void)sage::scene::FindComponentType("extension_probe");
    }
    else if (std::strcmp(event, "component-destroyed") == 0) ++componentDeaths;
}
struct Module {
#if defined(_WIN32)
    HMODULE Handle = LoadLibraryW(std::filesystem::u8path(modulePath).c_str());
    void* Symbol() { return reinterpret_cast<void*>(GetProcAddress(Handle, "DescribeSageExtension")); }
    ~Module() { if (Handle) FreeLibrary(Handle); }
#else
    void* Handle = dlopen(modulePath.c_str(), RTLD_NOW | RTLD_LOCAL);
    void* Symbol() { return dlsym(Handle, "DescribeSageExtension"); }
    ~Module() { if (Handle) dlclose(Handle); }
#endif
    Module() { if (!Handle) throw std::runtime_error("cannot load extension fixture"); }
    Module(const Module&) = delete;
};
// Ensure callbacks unregister before module closes even if a test throws.
struct Registration {
    ~Registration() { sage::scene::UnregisterComponent("extension_probe"); }
};
}

TEST(Extension_roundtrip_copy_refs_and_snapshot_teardown_before_real_unload) {
    for (int iteration = 0; iteration < 2; ++iteration) {
        const int beforeUnload = unloaded, beforeCallbacks = callbackDeaths;
        std::string serialized;
        {
            Module module;
            CHECK_EQ(unloaded, beforeUnload);
            auto describe = reinterpret_cast<DescribeExtension>(module.Symbol());
            if (!describe) throw std::runtime_error("missing fixture descriptor");
            Registration registration;
            {
                sage::scene::ComponentType type;
                describe(&type, Notify);
                CHECK_TRUE(sage::scene::RegisterComponent(std::move(type)));
            }
            auto descriptor = sage::scene::FindComponentType("extension_probe");
            if (!descriptor) throw std::runtime_error("extension not registered");
            std::weak_ptr<const sage::scene::ComponentType> retired = descriptor;
            auto snapshots = sage::scene::ComponentTypes();
            {
                // All registries and their type-erased pools must die while DLL/so is mapped.
                Scene source("Source");
                auto parent = source.CreateObject("Parent");
                auto child = source.CreateObject("Child");
                source.SetParent(child.Entity(), parent.Entity());
                descriptor->Load(source.Registry(), parent.Entity(),
                                 {{"label", "custom"}, {"target", child.Id()}, {"ticks", 17}});
                serialized = SceneSerializer::SaveToString(source);
                auto loaded = SceneSerializer::LoadFromString(serialized);
                auto restored = loaded->FindByName("Parent");
                auto state = descriptor->Save(loaded->Registry(), restored.Entity());
                CHECK_EQ(state.at("label").get<std::string>(), std::string("custom"));
                CHECK_EQ(state.at("target").get<int>(), child.Id());
                CHECK_EQ(state.at("ticks").get<int>(), 17);
                auto copy = sage::scene::CopySubtree(source, parent.Entity(), source, entt::null);
                const auto& children = source.Registry().get<HierarchyComponent>(copy.Entity()).Children;
                CHECK_EQ(children.size(), 1u);
                auto copied = descriptor->Save(source.Registry(), copy.Entity());
                CHECK_EQ(copied.at("ticks").get<int>(), 0);
                CHECK_EQ(copied.at("label").get<std::string>(), std::string("custom"));
                if (!children.empty()) {
                    CHECK_EQ(copied.at("target").get<int>(), source.Registry().get<IdComponent>(children[0]).Id);
                    CHECK_TRUE(copied.at("target").get<int>() != child.Id());
                }
                // Save/Load fallback has the same ref semantics as the custom Copy callback.
                auto fallback = *descriptor;
                fallback.Copy = {};
                CHECK_TRUE(sage::scene::RegisterComponent(std::move(fallback)));
                auto fallbackCopy = sage::scene::CopySubtree(source, parent.Entity(), source, entt::null);
                auto fallbackState = descriptor->Save(source.Registry(), fallbackCopy.Entity());
                CHECK_TRUE(fallbackState.at("target").get<int>() != child.Id());
                CHECK_EQ(fallbackState.at("ticks").get<int>(), 17);
            }
            CHECK_TRUE(componentDeaths > 0);
            CHECK_TRUE(sage::scene::UnregisterComponent("extension_probe"));
            CHECK_FALSE(bool(sage::scene::FindComponentType("extension_probe")));
            // Unregister removes publication; it is NOT a DLL lifetime barrier.
            CHECK_FALSE(retired.expired());
            descriptor.reset();
            CHECK_FALSE(retired.expired());
            CHECK_EQ(callbackDeaths, beforeCallbacks);
            snapshots.clear();
            CHECK_TRUE(retired.expired());
            CHECK_EQ(callbackDeaths, beforeCallbacks + 1);
            CHECK_EQ(unloaded, beforeUnload);
        }
        CHECK_EQ(unloaded, beforeUnload + 1);
        // Opening the saved scene without the module preserves unknown JSON.
        auto unknown = SceneSerializer::LoadFromString(serialized);
        auto json = nlohmann::json::parse(SceneSerializer::SaveToString(*unknown));
        bool found = false;
        for (const auto& object : json["objects"])
            if (object.contains("components") && object["components"].contains("extension_probe"))
                found = object["components"]["extension_probe"]["label"] == "custom";
        CHECK_TRUE(found);
    }
}

TEST(Extension_callback_destructors_can_reenter_on_unregister_and_replace) {
    Module module;
    auto describe = reinterpret_cast<DescribeExtension>(module.Symbol());
    if (!describe) throw std::runtime_error("missing fixture descriptor");
    Registration registration;
    const int before = callbackDeaths;
    reenter = true;
    struct Reset { ~Reset() { reenter = false; } } reset;
    for (int i = 0; i < 2; ++i) {
        sage::scene::ComponentType type;
        describe(&type, Notify);
        CHECK_TRUE(sage::scene::RegisterComponent(std::move(type)));
    }
    CHECK_EQ(callbackDeaths, before + 1); // replacement destroyed old captures
    CHECK_TRUE(sage::scene::UnregisterComponent("extension_probe"));
    CHECK_EQ(callbackDeaths, before + 2);
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    modulePath = argv[1];
    sage::ScopedEngineContext context;
    return sagetest::RunAll();
}
