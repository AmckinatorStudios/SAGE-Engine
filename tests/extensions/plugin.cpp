#include "ProbeAPI.h"
#include <memory>
#include <string>

namespace {
ExtensionEvent event = nullptr;
struct ModuleLifetime {
    ~ModuleLifetime() { if (event) event("module-unloaded"); }
} lifetime;
struct CallbackLifetime {
    ~CallbackLifetime() { event("callbacks-destroyed"); }
};
struct ExtensionData {
    std::string Label;
    sage::vars::EntityRef Target;
    int Ticks = 0;
    void ResetInstanceState() { Ticks = 0; }
    ~ExtensionData() { if (event) event("component-destroyed"); }
};
}

#if defined(_WIN32)
#define PROBE_EXPORT __declspec(dllexport)
#else
#define PROBE_EXPORT __attribute__((visibility("default")))
#endif
extern "C" PROBE_EXPORT void DescribeSageExtension(sage::scene::ComponentType* out, ExtensionEvent notify) {
    event = notify;
    auto lifetime = std::make_shared<CallbackLifetime>();
    *out = sage::scene::MakeComponentType<ExtensionData>(
        "extension_probe",
        [lifetime](const ExtensionData& data) {
            return nlohmann::json{{"label", data.Label}, {"target", data.Target.Id}, {"ticks", data.Ticks}};
        },
        [](const nlohmann::json& json, ExtensionData& data) {
            data.Label = json.at("label").get<std::string>();
            data.Target.Id = json.at("target").get<int>();
            data.Ticks = json.value("ticks", 0);
        },
        [](ExtensionData& data, const sage::scene::RefVisit& visit) { visit(data.Target); });
}
