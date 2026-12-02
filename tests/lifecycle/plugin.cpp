#include "PluginAPI.h"
#include <stdexcept>
#include <string>

#if defined(_WIN32)
#define PROBE_EXPORT __declspec(dllexport)
#else
#define PROBE_EXPORT __attribute__((visibility("default")))
#endif

// Destructor этого типа находится в модуле: dlclose во время распространения
// исключения воспроизводит обращение к выгруженному коду.
class ModuleFailure final : public std::runtime_error {
    EditorPluginContext* m_context;
public:
    ModuleFailure(EditorPluginContext* context, const char* text)
        : std::runtime_error(text), m_context(context) {}
    ~ModuleFailure() override { m_context->SetStatusMessage("exception"); }
};

class Probe final : public SageEditorPlugin {
    EditorPluginContext* m_context = nullptr;
public:
    ~Probe() override { if (m_context) m_context->SetStatusMessage("destroy"); }
    const char* Name() const override {
        if (m_context && std::string(m_context->SelectedEntityName()) == "name-throw")
            throw ModuleFailure(m_context, "name");
        return "lifecycle";
    }
    void OnLoad(EditorPluginContext& context) override {
        m_context = &context;
        context.Log("load");
    }
    void OnUnload() override {
        m_context->SetStatusMessage(PROBE_ID);
        if (std::string(m_context->SelectedEntityName()) == "throw")
            throw ModuleFailure(m_context, "unload");
    }
    void OnUpdate(float) override { FailCallback(); }
    void OnImGui() override { FailCallback(); }
    void FailCallback() {
        if (std::string(m_context->SelectedEntityName()) == "callback-throw")
            throw ModuleFailure(m_context, "callback");
    }
};

extern "C" PROBE_EXPORT SageEditorPlugin* CreateSageEditorPlugin() { return new Probe; }
extern "C" PROBE_EXPORT void DestroySageEditorPlugin(SageEditorPlugin* plugin) { delete plugin; }
