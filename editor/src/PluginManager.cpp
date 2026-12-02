#include "PluginManager.h"

#include <algorithm>
#include <memory>
#include <stdexcept>

#include "sage/core/Log.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

namespace {

template <typename Fn>
auto InvokePlugin(Fn&& fn) -> decltype(fn()) {
    std::string failure;
    try { return fn(); }
    catch (const std::exception& error) { failure = error.what(); }
    catch (...) { failure = "неизвестное исключение нативного плагина"; }
    // Объект исключения плагина уничтожается до выхода из границы вызова.
    throw std::runtime_error(failure);
}

// Очистка не должна терять исходное исключение и прерывать остановку хоста.
void ReportCleanupError(const char* operation) noexcept {
    try { LOG_ERROR("Plugins") << "Исключение плагина при " << operation; }
    catch (...) {}
}

struct LoadRollback {
    SageEditorPlugin* Instance;
    ~LoadRollback() {
        if (Instance) {
            try { Instance->OnUnload(); }
            catch (...) { ReportCleanupError("откате OnLoad"); }
        }
    }
};

#ifdef _WIN32
constexpr const char* kPluginExt = ".dll";
void* PlatformOpen(const fs::path& path) { return static_cast<void*>(LoadLibraryA(path.string().c_str())); }
void* PlatformSymbol(void* handle, const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle), name));
}
void PlatformClose(void* handle) { FreeLibrary(static_cast<HMODULE>(handle)); }
std::string PlatformLastError() { return "LoadLibrary/GetProcAddress failed (code " + std::to_string(GetLastError()) + ")"; }
#else
constexpr const char* kPluginExt = ".so";
void* PlatformOpen(const fs::path& path) { return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL); }
void* PlatformSymbol(void* handle, const char* name) { return dlsym(handle, name); }
void PlatformClose(void* handle) { dlclose(handle); }
std::string PlatformLastError() {
    const char* err = dlerror();
    return err ? err : "unknown dlopen/dlsym error";
}
#endif

} // namespace

void PluginManager::LoadAll(const fs::path& directory, EditorPluginContext& ctx,
                            const std::function<bool(const fs::path&)>& wanted) {
    std::error_code ec;
    if (!fs::is_directory(directory, ec)) {
        LOG_INFO("Plugins") << "Каталог плагинов не найден (" << directory.string() << "), пропускаю";
        return;
    }
    for (const fs::path& file : Find(directory)) {
        if (wanted && !wanted(file)) continue;
        try { LoadOne(file, ctx); }
        catch (...) {
            LOG_ERROR("Plugins") << "Исключение при загрузке " << file.string();
        }
    }
}

std::vector<fs::path> PluginManager::Find(const fs::path& directory) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(directory, ec)) {
        if (ec) break;
        if (entry.is_regular_file(ec) && entry.path().extension() == kPluginExt) out.push_back(entry.path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

const char* PluginManager::Extension() { return kPluginExt; }

bool PluginManager::IsLoaded(const fs::path& file) const {
    for (const auto& p : m_plugins)
        if (p.Path == file.string()) return true;
    return false;
}

std::string PluginManager::NameOf(const fs::path& file) const {
    for (const auto& p : m_plugins)
        if (p.Path == file.string())
            return InvokePlugin([&] { return std::string(p.Instance->Name()); });
    return {};
}

bool PluginManager::LoadOne(const fs::path& file, EditorPluginContext& ctx) {
    if (IsLoaded(file)) return true;
    void* handle = PlatformOpen(file);
    if (!handle) {
        LOG_ERROR("Plugins") << "Не удалось загрузить " << file.string() << ": " << PlatformLastError();
        return false;
    }
    // Модуль обязан пережить объект и его deleter даже при исключении OnLoad.
    std::unique_ptr<void, decltype(&PlatformClose)> module(handle, &PlatformClose);
    // InvokePlugin уничтожит исключение DLL, пока module ещё удерживается.
    return InvokePlugin([&] {
        auto create = reinterpret_cast<CreatePluginFn>(PlatformSymbol(handle, kCreatePluginSymbol));
        auto destroy = reinterpret_cast<DestroyPluginFn>(PlatformSymbol(handle, kDestroyPluginSymbol));
        if (!create || !destroy) {
            LOG_ERROR("Plugins") << file.string() << ": не найдены символы "
                                 << kCreatePluginSymbol << "/" << kDestroyPluginSymbol;
            return false;
        }
        SageEditorPlugin* instance = create();
        if (!instance) {
            LOG_ERROR("Plugins") << file.string() << ": " << kCreatePluginSymbol << " вернул nullptr";
            return false;
        }
        std::unique_ptr<SageEditorPlugin, DestroyPluginFn> owner(instance, destroy);
        LoadRollback rollback{instance};
        instance->OnLoad(ctx);
        LOG_INFO("Plugins") << "Загружен плагин: " << instance->Name() << " (" << file.filename().string() << ")";
        LoadedPlugin loaded;
        loaded.Handle = handle;
        loaded.Destroy = destroy;
        loaded.Instance = instance;
        loaded.Path = file.string();
        m_plugins.push_back(loaded);
        rollback.Instance = nullptr;
        owner.release();
        module.release();
        return true;
    });
}

void PluginManager::UnloadOne(const fs::path& file) {
    for (size_t i = 0; i < m_plugins.size(); ++i) {
        if (m_plugins[i].Path != file.string()) continue;
        LoadedPlugin p = std::move(m_plugins[i]);
        m_plugins.erase(m_plugins.begin() + (long)i);
        Release(p);
        return;
    }
}

void PluginManager::Release(LoadedPlugin& p) noexcept {
    try { p.Instance->OnUnload(); }
    catch (...) { ReportCleanupError("OnUnload"); }
    try { p.Destroy(p.Instance); }
    catch (...) {
        // При нарушении контракта Destroy память объекта может ещё хранить
        // vtable модуля. Оставить библиотеку загруженной безопаснее dlclose.
        ReportCleanupError("Destroy (модуль оставлен в памяти)");
        return;
    }
    PlatformClose(p.Handle);
    try { LOG_INFO("Plugins") << "Выгружен плагин: " << p.Path; }
    catch (...) {}
}

void PluginManager::UnloadAll() noexcept {
    // Обратный порядок позволяет поздним расширениям использовать ранние
    // до своего OnUnload. Снимаем запись до вызова внешнего кода.
    while (!m_plugins.empty()) {
        LoadedPlugin p = std::move(m_plugins.back());
        m_plugins.pop_back();
        Release(p);
    }
}

void PluginManager::UpdateAll(float dt) {
    for (auto& p : m_plugins) InvokePlugin([&] { p.Instance->OnUpdate(dt); });
}

void PluginManager::ImGuiAll() {
    for (auto& p : m_plugins) InvokePlugin([&] { p.Instance->OnImGui(); });
}
