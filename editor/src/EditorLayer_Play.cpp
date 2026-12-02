// ---------------------------------------------------------------------------
// EditorLayer — режим игры внутри редактора.
//
// Play/Stop и всё, что между ними. Отдельно, потому что это единственное
// место редактора, где сцена живёт НЕ как документ: она запускается, её меняют
// скрипты, и по Stop она обязана вернуться ровно в то состояние, в котором её
// оставил человек. Смешивать это с редактированием опасно — именно на границе
// «играем/правим» и появляются потери работы.
//
// Часть класса EditorLayer: объявления методов остались в EditorLayer.h, здесь
// только тела. Разбит он ровно потому, что дорос до двух с половиной тысяч
// строк, в которых рядом лежали сборка игры, отмена правки и раскладка окон —
// три области, у которых нет ничего общего, кроме имени класса.
// ---------------------------------------------------------------------------
#include "EditorLayer.h"

#include "sage/audio/AudioSystem.h"
#include "sage/assets/Pack.h"
#include "sage/scene/SceneFlow.h"

#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <ctime>
#include <stdexcept>

#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/euler_angles.hpp>

#include "imgui.h"
#include "imgui_internal.h" // DockBuilder API (создание раскладки по умолчанию)
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "ImGuizmo.h"

#include "EditorTheme.h"
#include "EditorIcons.h"
#include "ModelMaterialImport.h"
#include "sage/render/DebugView.h"
#include "sage/app/Application.h"
#include "sage/core/Paths.h"
#include "sage/render/ModelMaterial.h"
#include "sage/assets/AssetDatabase.h"
#include "sage/core/Systems.h"
#include "sage/core/Version.h"
#include "sage/core/CrashHandler.h"
#include "sage/render/MeshRaycast.h"
#include "sage/render/ResourceManager.h"
#include "sage/render/Screenshot.h"
#include "sage/render/LightingUpload.h"
#include "sage/anim/AnimationSystem.h"
#include "sage/ecs/LightSystem.h"
#include "sage/ecs/RenderSystem.h"
#include "sage/gi/GI.h"
#include "sage/scene/Components.h"
#include "sage/ui/UI.h"
#include "sage/ui/UIDemos.h"
#include "sage/ui/UIPresets.h"
#include "sage/ui/UISceneSystem.h"
#include "sage/scene/Prefab.h"
#include "sage/scene/SceneSerializer.h"
#include "Localization.h"

namespace fs = std::filesystem;

namespace {

// Пересечение луча с произвольным AABB [bmin, bmax] в локальном пространстве
// объекта (slab-тест). Возвращает t входа (>=0) или отрицательное при промахе.
float RayBox(const glm::vec3& ro, const glm::vec3& rd, const glm::vec3& bmin, const glm::vec3& bmax) {
    glm::vec3 inv = 1.0f / rd; // IEEE inf при нулевой компоненте — slab-тест это переживает
    glm::vec3 t0 = (bmin - ro) * inv;
    glm::vec3 t1 = (bmax - ro) * inv;
    glm::vec3 tmin = glm::min(t0, t1), tmax = glm::max(t0, t1);
    float tNear = std::max({tmin.x, tmin.y, tmin.z});
    float tFar  = std::min({tmax.x, tmax.y, tmax.z});
    if (tNear > tFar || tFar < 0.0f) return -1.0f;
    return tNear >= 0.0f ? tNear : tFar;
}

// Луч vs единичный куб [-0.5,0.5]^3 — маркеры невидимых сущностей (камера/свет).
float RayUnitCube(const glm::vec3& ro, const glm::vec3& rd) {
    return RayBox(ro, rd, glm::vec3(-0.5f), glm::vec3(0.5f));
}

constexpr float kStatusBarHeight = 26.0f;

} // namespace


// ============================================================================
//  Play-режим
// ============================================================================

// Слой добавляет к сессии ровно то, чего она про редактор знать не должна:
// заметку шаблона, фокус панелей и способ восстановить сцену.
PlayContext EditorLayer::MakePlayContext() {
    PlayContext ctx;
    ctx.ScenePtr = &m_scenePtr;
    ctx.Systems = &m_systems;
    ctx.Particles = &m_renderer.Particles();
    ctx.Billboards = &m_renderer.Billboards();
    ctx.ProjectDir = m_project.Dir();
    ctx.RestoreScene = [this](const std::string& s) { return RestoreSceneFromString(s); };
    ctx.LoadSceneForPlay = [this](const std::string& name) { return LoadSceneForPlay(name); };
    ctx.ApplyProjectInputMapping = [this] { ApplyProjectInputMapping(); };
    return ctx;
}

// РЕЖИМ WINDOW: игра — настоящий SagePlayer в своём окне.
//
// Редактор остаётся в режиме правки (m_play не трогаем): сцена, история и ввод
// живут как обычно. Плееру отдаём то, что человек видит сейчас: текущую сцену
// (в том числе несохранённую) и настройки из Game Settings (в том числе ещё не
// сохранённые в sage.cfg) — файлами во временной папке и через SAGE_PLAY_SCENE /
// SAGE_CONFIG_FILE. Файлы проекта при этом не меняются.
bool EditorLayer::StartExternalGame() {
    if (!m_project.Loaded() || !m_scene) {
        SetStatusMessage(T("Open a project to run the game"));
        return false;
    }
#if defined(_WIN32)
    const char* nativeId = "windows-x64";
#elif defined(__APPLE__)
    const char* nativeId = "macos-arm64";
#else
    const char* nativeId = "linux-x64";
#endif
    fs::path player;
    std::string reason;
    for (const BuildTargetInfo& t : BuildTargets()) {
        if (t.Id != nativeId) continue;
        if (t.Available) player = t.PlayerPath;
        else reason = t.UnavailableReason;
    }
    if (player.empty()) {
        LOG_ERROR("Editor") << "Play (окно): плеер не найден: " << reason;
        SetStatusMessage(reason.empty() ? T("SagePlayer not found") : reason);
        return false;
    }
    std::error_code ec;
    m_externalTemp = fs::temp_directory_path(ec) / ("sage_play_" + std::to_string((unsigned long long)std::time(nullptr)));
    fs::create_directories(m_externalTemp, ec);
    const fs::path scene = m_externalTemp / "play.sage";
    const fs::path cfg = m_externalTemp / "play.cfg";
    try {
        std::ofstream f(scene, std::ios::binary);
        f << SceneSerializer::SaveToString(*m_scene);
        if (!f) throw std::runtime_error("не записать сцену");
    } catch (const std::exception& e) {
        LOG_ERROR("Editor") << "Play (окно): сцена не записана: " << e.what();
        SetStatusMessage(T("Could not prepare the scene for the game window"));
        fs::remove_all(m_externalTemp, ec);
        return false;
    }
    if (!m_settings.SaveFile(sage::PathToUtf8(cfg))) {
        fs::remove_all(m_externalTemp, ec);
        return false;
    }
    std::string err;
    if (!m_external.Start(player, m_project.Dir(),
                          {{"SAGE_PLAY_SCENE", sage::PathToUtf8(scene)},
                           {"SAGE_CONFIG_FILE", sage::PathToUtf8(cfg)}},
                          err)) {
        LOG_ERROR("Editor") << "Play (окно): не запустить плеер: " << err;
        SetStatusMessage(T("Could not start the game window"));
        fs::remove_all(m_externalTemp, ec);
        return false;
    }
    m_externalRunning = true;
    LOG_INFO("Editor") << "Play (окно): запущен " << player.string();
    return true;
}

void EditorLayer::StopExternalGame() {
    m_external.Stop();
    m_externalRunning = false;
    std::error_code ec;
    if (!m_externalTemp.empty()) fs::remove_all(m_externalTemp, ec);
    m_externalTemp.clear();
}

// Закрыли окно игры — Play считается остановленным, редактор уже в рабочем виде.
void EditorLayer::PollExternalGame() {
    if (m_externalRunning && !m_external.Running()) {
        LOG_INFO("Editor") << "Play (окно): игра завершилась";
        StopExternalGame();
    }
}

void EditorLayer::StartPlay() {
    if (m_externalRunning) return;
    if (m_game.WindowMode()) {
        if (!m_play.Active()) StartExternalGame();
        return;
    }
    StartEmbeddedPlay();
}

void EditorLayer::StartEmbeddedPlay() {
    // Просмотр твина вернуть ДО копирования сцены в игру: иначе игра началась
    // бы с объектом там, куда его довёл просмотр.
    m_tween.StopPreview(*this);
    m_scenePtr = m_scene.get();
    // Где лежат сцены — для scene:Load/LoadAdditive/List в игре: папка сцен
    // проекта. И ход игры — с чистого листа: параметры и «откуда пришли» от
    // прошлого запуска Play этому не принадлежат.
    {
        namespace fs = std::filesystem;
        const fs::path dir = m_project.Loaded() ? m_project.ScenesDir() : fs::path();
        sage::scene::SceneLocator where;
        where.Resolve = [dir](const std::string& name) {
            std::error_code ec;
            const fs::path p = dir / (name + ".sage");
            return !dir.empty() && fs::is_regular_file(p, ec) ? p.string() : std::string();
        };
        where.List = [dir] {
            std::vector<std::string> names;
            std::error_code ec;
            if (!dir.empty())
                for (const auto& entry : fs::directory_iterator(dir, ec))
                    if (entry.path().extension() == ".sage") names.push_back(entry.path().stem().string());
            return names;
        };
        sage::scene::SetSceneLocator(std::move(where));
        sage::scene::ResetTransit(m_scenePath.empty() ? m_scene->Name() : m_scenePath.stem().string());
    }
    PlayContext ctx = MakePlayContext();
    if (m_play.Start(ctx) < 0) return;
    FocusPlayTarget();
}

// КУДА СМОТРЕТЬ ПОСЛЕ «ИГРАТЬ» — ЗАВИСИТ ОТ ТОГО, ЧТО ЧЕЛОВЕК ДЕЛАЕТ.
//
// Панель Game живёт в рабочем месте сцены. Пока фокус уходил только к ней,
// запуск из режима интерфейса не показывал ВООБЩЕ НИЧЕГО: человек верстал меню,
// жал «Играть» — и оставался на холсте с гизмо, а игра шла в окне, которого на
// экране нет. В режиме интерфейса передний план занимает предпросмотр: тот же
// кадр, и по нему можно щёлкать.
//
// Отдельной функцией, а не строкой внутри StartPlay, потому что это решение
// проверяется само по себе: запускать настоящую игру ради вопроса «какое окно
// вывести вперёд» значит проверять совсем другое.
void EditorLayer::FocusPlayTarget() {
    if (m_workspace == EditorWorkspace::Interface) {
        m_panels[EditorPanel::InterfacePreview] = true;
        m_uiPreview.RequestFocus();
    } else {
        // Окно игры — в пространстве сцены; уровень у них один, и переход
        // игру не останавливает (SetWorkspace).
        if (m_workspace == EditorWorkspace::Animation) SetWorkspace(EditorWorkspace::Scene);
        m_game.RequestFocus();
    }
}

// ПЕРЕСТАВИТЬ ТЕЛО ТУДА, КУДА ЕГО ПОСТАВИЛИ МЫШЬЮ (см. EditorHost.h).
//
// Мировая поза, а не локальная: физика живёт в мире, а у объекта может быть
// родитель. Дети тела при этом не трогаются — у них свои тела, если они есть,
// и физика разберётся с ними сама.
void EditorLayer::SyncBodyToTransform(GameObject object) {
    if (!m_play.Active() || !object.Valid() || !m_scene) return;
    if (PhysicsScene* physics = m_play.Physics())
        physics->TeleportEntity(*m_scene, object.Entity());
}

void EditorLayer::StopPlay() {
    if (m_externalRunning) StopExternalGame();
    if (!m_play.Active()) return;
    m_scenePtr = m_scene.get();
    PlayContext ctx = MakePlayContext();
    if (!m_play.Stop(ctx)) {
        SetStatusMessage(T("Scene restore failed. Retry Stop; the original snapshot is retained."));
        return;
    }
    m_viewport.RequestFocus(); // вернулись к редактированию — Viewport вперёд
}

// Мышь и текст панели Game — интерфейсу сцены. Клавиши редактирования берутся
// из ImGui: он уже слушает окно, и второй обработчик на те же клавиши спорил бы
// с ним за автоповтор.
void EditorLayer::UpdatePlayUiInput(float dt) {
    if (!m_scene) return;
    PlayUiInput in;
    // ВВОД БЕРЁТСЯ У ТОГО ОКНА, В КОТОРОЕ СМОТРЯТ. Игровой кадр показывают
    // двое: панель Game в режиме сцены и предпросмотр в режиме интерфейса.
    // Пока спрашивали только первую, интерфейс, свёрстанный в режиме
    // интерфейса, там же и не проверялся — кнопки не нажимались.
    //
    // Предпросмотр имеет приоритет ТОЛЬКО когда мышь над ним или он в фокусе:
    // иначе он отнимал бы ввод у панели Game, просто оставаясь открытым.
    const bool viaPreview = m_uiPreview.MouseInside() || m_uiPreview.Focused();
    if (viaPreview) {
        in.MouseInside = m_uiPreview.MouseInside();
        in.MouseDown = m_uiPreview.MouseDown();
        in.Focused = m_uiPreview.Focused();
        in.MouseX = m_uiPreview.MouseX();
        in.MouseY = m_uiPreview.MouseY();
        in.TypedText = m_uiPreview.TypedText();
    } else {
        in.MouseInside = m_game.MouseInside();
        in.MouseDown = m_game.MouseDown();
        in.Focused = m_game.Focused();
        in.MouseX = m_game.MouseX();
        in.MouseY = m_game.MouseY();
        in.TypedText = m_game.TypedText();
    }
    in.GameWidth = m_renderer.GameWidth();
    in.GameHeight = m_renderer.GameHeight();
    in.DeltaTime = dt;
    // Колесо — только пока курсор над игровым окном: иначе список в игре
    // крутился бы от колеса, которым отъезжают во вьюпорте сцены.
    if (in.MouseInside) in.Wheel = ImGui::GetIO().MouseWheel;
    if (in.Focused) {
        in.Backspace = ImGui::IsKeyPressed(ImGuiKey_Backspace, true);
        in.Delete = ImGui::IsKeyPressed(ImGuiKey_Delete, true);
        in.Left = ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true);
        in.Right = ImGui::IsKeyPressed(ImGuiKey_RightArrow, true);
        in.Home = ImGui::IsKeyPressed(ImGuiKey_Home, true);
        in.End = ImGui::IsKeyPressed(ImGuiKey_End, true);
        in.Enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false);
        in.Escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        in.Tab = ImGui::IsKeyPressed(ImGuiKey_Tab, false);
        in.Up = ImGui::IsKeyPressed(ImGuiKey_UpArrow, true);
        in.Down = ImGui::IsKeyPressed(ImGuiKey_DownArrow, true);
        in.Shift = ImGui::GetIO().KeyShift;
    }
    m_play.UpdateUiInput(*m_scene, in);
}

// ============================================================================
//  Undo/Redo (снапшот-модель) + dirty-маркер
// ============================================================================

// СЦЕНА ДЛЯ ИГРЫ, А НЕ ДЛЯ ПРАВКИ.
//
// Переход `scene:Load("level2")` во время Play обязан подменить ИГРАЕМУЮ
// сцену и не трогать документ: ни пути открытой сцены, ни истории правок, ни
// отметки «изменено». Stop вернёт человека ровно туда, где он был, вместе с
// несохранённой работой.
//
// Имя — как в скрипте: "level2" (без папки и расширения). Путь с расширением
// тоже принимается: человек, пишущий "level2.sage", имел в виду то же самое, и
// отвечать ему «сцена не найдена» — вредничать.
bool EditorLayer::LoadSceneForPlay(const std::string& name) {
    if (name.empty()) return false;
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path path = name;
    if (path.extension() != ".sage") path += ".sage";
    if (!path.is_absolute() && !fs::exists(path, ec) && m_project.Loaded())
        path = m_project.ScenesDir() / path.filename();
    if (!fs::exists(path, ec)) {
        LOG_ERROR("Editor") << "Play: сцены нет: " << path.string();
        return false;
    }
    try {
        std::unique_ptr<Scene> loaded = SceneSerializer::Load(path.string());
        if (!loaded) return false;
        m_scene = std::move(loaded);
        m_scenePtr = m_scene.get();
        // Выбор принадлежал ПРЕЖНЕЙ сцене: его номера в новой означают другие
        // объекты, и оставить его значило бы показать в инспекторе чужое.
        m_selection.Clear();
        m_selection.Unlock();
        LOG_INFO("Editor") << "Play: перешли на сцену " << path.filename().string() << " ("
                           << m_scene->Count() << " объектов)";
        return true;
    } catch (const std::exception& e) {
        LOG_ERROR("Editor") << "Play: сцена не загрузилась (" << path.string() << "): " << e.what();
        return false;
    }
}

bool EditorLayer::RestoreSceneFromString(const std::string& snapshot) {
    try {
        std::unique_ptr<Scene> restored = SceneSerializer::LoadFromString(snapshot);
        if (!restored) return false;
        // Запечённый GI переезжает указателем: строковый снапшот не тащит
        // страницы лайтмап, а бейк валиден для той же статичной геометрии
        // (Transplant сверяет отпечаток и при несовпадении не переносит).
        if (m_scene && restored) sage::gi::Transplant(*m_scene, *restored);
        m_scene = std::move(restored);
        // Указатель, с которым работает Play-сессия, обязан ехать за сценой:
        // восстановление снимка — это ЗАМЕНА объекта, и оставленный старый
        // адрес читался бы уже освобождённой памятью.
        m_scenePtr = m_scene.get();
        // Выбор хранится как id, а сериализатор сохраняет id — выбор переживает
        // откат, если сущность существует в снапшоте (иначе Get() даст invalid).
        return true;
    } catch (const std::exception& e) {
        LOG_ERROR("Editor") << "Scene restore failed: " << e.what();
        return false;
    }
}
