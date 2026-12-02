// ---------------------------------------------------------------------------
// EditorLayer — ассеты и попадание мышью во вьюпорт.
//
// Перетащенный в окно файл, ассет, брошенный во вьюпорт, назначение материала
// и выбор объекта под курсором. Вместе они здесь не случайно: и то и другое —
// это ЛУЧ ИЗ ЭКРАНА В СЦЕНУ. Бросок ассета должен попасть туда же, куда попал
// бы щелчок, и разъехаться этим двум путям нельзя.
//
// Часть класса EditorLayer: объявления методов остались в EditorLayer.h, здесь
// только тела. Разбит он ровно потому, что дорос до двух с половиной тысяч
// строк, в которых рядом лежали сборка игры, отмена правки и раскладка окон —
// три области, у которых нет ничего общего, кроме имени класса.
// ---------------------------------------------------------------------------
#include "ModelHierarchy.h"
#include <limits>
#include "EditorLayer.h"
#include "sage/ui/InterfaceSource.h"
#include "sage/ui/UI.h"
#include <sstream>
#include "sage/scene/VisualScriptComponent.h"
#include "sage/scene/AiAgentComponent.h"
#include "sage/ai/Graph.h"
#include "ModelImportDialog.h"
#include "sage/assets/Pack.h"

#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <fstream>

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
#include "AssetSlot.h"
#include "ObjectSlot.h"
#include "TextureSet.h"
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
#include "AssetExt.h"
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


void EditorLayer::HandleDroppedFiles() {
    if (m_droppedFiles.empty()) return;
    std::vector<std::string> dropped;
    dropped.swap(m_droppedFiles);

    // ПОКА НА ЭКРАНЕ СТАРТОВОЕ ОКНО, брошенный файл принадлежит ему: там
    // перетаскивание означает «добавь этот проект в список», а не «внеси файл
    // в ассеты». Без этой ветки папка, брошенная на стартовое окно, молча
    // копировалась бы в ассеты того проекта, который откроют следующим.
    if (!m_project.Loaded() || m_launcherRequested) {
        m_launcher.AcceptDroppedFiles(dropped, m_projects);
        return;
    }

    int imported = 0;
    std::vector<fs::path> broughtIn;   // что внесено — для окна настроек импорта моделей
    std::string lastError;
    for (const std::string& raw : dropped) {
        const fs::path path(raw);
        std::error_code ec;

        // Папка вносится ЦЕЛИКОМ, вместе с содержимым.
        //
        // Раньше редактор отвечал на неё отказом «папку перетащить нельзя —
        // бросьте файлы». Со стороны это выглядело как «ничего не происходит»:
        // строку состояния внизу окна при перетаскивании никто не читает. А
        // именно папкой приходит любой скачанный набор — модель со своими
        // текстурами, набор интерфейса, тайлсет. Раскладывать его по файлам
        // вручную, чтобы движок согласился их принять, — работа .
        if (fs::is_directory(path, ec)) {
            const fs::path dest = m_assetsCwd / path.filename();
            std::error_code copyEc;
            fs::copy(path, dest, fs::copy_options::recursive, copyEc);
            if (copyEc) {
                lastError = copyEc.message();
                LOG_ERROR("Editor") << "Перетаскивание папки: " << copyEc.message();
                continue;
            }
            // База ассетов должна узнать о новых файлах сразу: иначе ссылки на
            // них считаются битыми до следующего открытия проекта.
            sage::AssetDatabase::Instance().ScanProject(m_project.Dir().string());
            ++imported;
            broughtIn.push_back(dest);
            m_assets.Select(dest);
            LOG_INFO("Editor") << "Внесена папка: " << dest.string();
            continue;
        }

        const std::string ext = sage::editor::ToLowerExt(path);
        if (ext == ".sageproj") {
            std::string err;
            if (!OpenProject(path.string(), err)) SetStatusMessage(T("Failed to open the project: ") + err);
            continue;
        }
        if (ext == ".sage") {
            // Сцена ОТКРЫВАЕТСЯ. Если она из другого проекта, ссылки внутри неё
            // указывают в тот проект, и об этом честнее сказать сразу.
            if (m_project.AssetRef(path) == path.generic_string())
                SetStatusMessage(T("This scene is not from this project — assets may not be found"));
            OpenSceneWithPrompt(path);
            continue;
        }

        const AssetsPanel::ImportReport rep = AssetsPanel::ImportAsset(path, m_assetsCwd);
        if (!rep.Ok) {
            lastError = rep.Error;
            continue;
        }
        ++imported;
        broughtIn.push_back(rep.Created);
        m_assets.Select(rep.Created);
        for (const std::string& missing : rep.Missing)
            LOG_WARN("Editor") << "Перетаскивание: спутник не найден — " << missing;
    }

    // Модели среди внесённого — окно настроек импорта (ModelImportDialog.h).
    if (!broughtIn.empty()) {
        std::vector<fs::path> models;
        for (const fs::path& p : broughtIn)
            for (fs::path& m : sage::editor::modelimport::ModelsNeedingSettings(p))
                models.push_back(std::move(m));
        sage::editor::modelimport::Ask(std::move(models));
    }

    if (imported == 1) SetStatusMessage(T("Brought into the project: ") + m_assets.Selected().filename().string());
    else if (imported > 1) SetStatusMessage(T("Files brought into the project: ") + std::to_string(imported));
    else if (!lastError.empty()) SetStatusMessage(T("Import failed: ") + lastError);
}

// «Показать в Assets»: перейти в папку файла, выделить его и открыть панель.
//
// Путь в компоненте относительный (см. Project::AssetRef), а текущая папка
// процесса — не обязательно корень проекта, поэтому сначала превращаем ссылку в
// настоящий путь. Панель открываем принудительно: команда «покажи, где лежит»,
// после которой ничего не появилось (панель была закрыта), выглядит как
// поломка.
void EditorLayer::ShowAssetInPanel(const fs::path& path) {
    if (path.empty()) return;
    fs::path full = path;
    std::error_code ec;
    if (!fs::exists(full, ec)) full = m_project.Dir() / path;
    if (!fs::exists(full, ec)) {
        SetStatusMessage(T("File not found: ") + path.string());
        return;
    }
    m_panels[EditorPanel::Assets] = true;
    m_assetsCwd = full.parent_path();
    m_assets.Select(full);
}

// ============================================================================
//  Пикинг из вьюпорта
// ============================================================================

void EditorLayer::PickAtViewport(float u, float v, bool additive) {
    PickAtViewportWith(m_view, m_proj, u, v, additive);
}

bool EditorLayer::ApplyAssetToEntity(int entityId, const fs::path& asset) {
    GameObject obj = m_scene->Get(entityId);
    if (!obj.Valid()) return false;

    const std::string ext = sage::editor::ToLowerExt(asset);
    const std::string ref = m_project.AssetRef(asset);

    if (ext == ".sagemat") {
        PushUndoSnapshot();
        // AssignMaterial, а не три присваивания: он же возвращает в нейтраль
        // поправки экземпляра. Красный материал на зелёном кубе иначе даёт
        // бурое пятно — цвет объекта множится на albedo материала.
        // get_or_emplace, а не Renderer(): бросить материал можно и на ПУСТОЙ
        // объект — у него меша нет. Бросок означает «пусть выглядит так», и
        // отказывать на этом месте было бы странно; компонент заводится сам.
        AssignMaterial(m_scene->Registry().get_or_emplace<MeshRendererComponent>(obj.Entity()),
                       ref, ResourceManager::Instance().GetMaterial(ref));
        SetStatusMessage(T("Material assigned: ") + asset.filename().string());
        return true;
    }
    if (ext == ".lua" || ext == ".slua") {
        PushUndoSnapshot();
        // Скрипт ДОБАВЛЯЕТСЯ к уже висящим: брошенный на объект файл — ещё одно
        // поведение, а не замена прежних с их настройками. Тот же файл второй
        // раз не вешается — повторный бросок почти всегда случайность.
        ScriptComponent& sc = m_scene->Registry().get_or_emplace<ScriptComponent>(obj.Entity());
        bool already = false;
        for (const ScriptEntry& e : sc.Scripts) already = already || e.Path == ref;
        if (!already) sc.Add(ref);
        SetStatusMessage(T("Script assigned: ") + asset.filename().string());
        return true;
    }
    // ГРАФЫ — каждый в свой компонент: Script Graph — логика объекта, AI Graph
    // — поведение персонажа. Вид проверяется по файлу: устаревший граф задачи
    // (.vgraph вида task) объекту не назначается — у него нет событий объекта.
    if (ext == ".sgraph" || ext == ".vgraph" || ext == ".aigraph") {
        sage::ai::GraphDoc doc;
        std::string text, err;
        {
            std::ifstream f(asset, std::ios::binary);
            std::stringstream ss;
            ss << f.rdbuf();
            text = ss.str();
        }
        if (!sage::ai::LoadGraph(text, doc, err) || !sage::ai::CheckGraphFile(sage::PathToUtf8(asset), doc.Kind, err)) {
            SetStatusMessage(T("The graph cannot be assigned: ") + err);
            return true;
        }
        PushUndoSnapshot();
        if (doc.Kind == sage::ai::GraphKind::Behavior) {
            auto& ai = m_scene->Registry().get_or_emplace<AiAgentComponent>(obj.Entity());
            ai.Graph = ref;   // память персонажа, уже настроенная, остаётся
            SetStatusMessage(T("AI Graph assigned: ") + asset.filename().string());
            return true;
        }
        if (doc.Kind != sage::ai::GraphKind::Script) {
            SetStatusMessage(T("Only a Script Graph of an object can be assigned (this one is a function or an old task)"));
            return true;
        }
        auto& vs = m_scene->Registry().get_or_emplace<VisualScriptComponent>(obj.Entity());
        vs.Graph = ref;
        SetStatusMessage(T("Script Graph assigned: ") + asset.filename().string());
        return true;
    }
    if (ModelLoader::IsSupportedModel(ext)) {
        std::shared_ptr<Mesh> mesh = ResourceManager::Instance().GetModel(ref);
        if (!mesh) {
            SetStatusMessage(T("The model failed to load: ") + asset.filename().string() +
                             T(" — details in Console"));
            return true;
        }
        PushUndoSnapshot();
        // Компонент обязан быть до настройки модели — и у пустого объекта его
        // нет, поэтому заводим, а не читаем.
        m_scene->Registry().get_or_emplace<MeshRendererComponent>(obj.Entity());
        ReportModelMaterials(SetEntityMesh(m_project, m_scene->Registry(), obj.Entity(),
                                           MeshRef::Type::Model, ref, std::move(mesh)));
        SetStatusMessage(T("Mesh replaced: ") + asset.filename().string());
        return true;
    }
    // КАРТИНКА — ЭТО НАБОР КАРТ, А НЕ ОДНА ТЕКСТУРА.
    //
    // Текстуры скачивают наборами: рядом лежат albedo, normal, roughness,
    // metallic, ao. Раньше бросок картинки на объект отвечал «этот файл нельзя
    // назначить объекту», и единственным путём было создать материал руками и
    // разложить пять карт по слотам, зная, какой файл в какой слот. Понятно, до
    // какого слота доходили: до albedo. Отсюда и вывод, который и звучал, —
    // «работает только albedo, остальные карты игнорируются».
    if (assetslot::Accepts(assetslot::Kind::Texture, asset)) {
        PushUndoSnapshot();
        std::string status;
        const std::string matRef = MaterialFromTextureSet(asset, status);
        if (matRef.empty()) {
            SetStatusMessage(status);
            return true;
        }
        AssignMaterial(m_scene->Registry().get_or_emplace<MeshRendererComponent>(obj.Entity()),
                       matRef, ResourceManager::Instance().GetMaterial(matRef));
        SetStatusMessage(status);
        return true;
    }

    // ПРЕФАБ НА ОБЪЕКТ — РЕБЁНКОМ. Заменять им объект нельзя (он сам себе
    // поддерево), а «положить внутрь» — то, что обещает подсказка при броске на
    // строку иерархии: оружие в руку персонажа, лампу на столб. Встаёт в точку
    // самого родителя.
    if (ext == ".sageprefab") {
        PushUndoSnapshot();
        // Путь — РАЗРЕШЁННЫЙ от проекта: ссылка относительная, а текущая
        // папка процесса не обязана быть корнем проекта.
        const int child =
            sage::scene::InstantiatePrefab(*m_scene, sage::AssetDatabase::Instance().LocatePath(ref));
        if (child < 0) {
            SetStatusMessage(T("The prefab could not be placed: ") + asset.filename().string());
            return true;
        }
        GameObject made = m_scene->Get(child);
        m_scene->SetParent(made.Entity(), obj.Entity());
        if (Transform* tr = m_scene->Registry().try_get<Transform>(made.Entity())) tr->Position = glm::vec3(0.0f);
        m_selection.SetPrimary(child);
        SetStatusMessage(T("Prefab added inside: ") + obj.Name());
        return true;
    }

    SetStatusMessage(T("This file cannot be assigned to an object"));
    return false;
}

// Материал из набора карт, лежащих рядом с этой картинкой. Возвращает ссылку
// проекта на .sagemat (пусто — не получилось), status — строка для человека.
std::string EditorLayer::MaterialFromTextureSet(const fs::path& texture, std::string& status) {
    const sage::editor::TextureSet set = sage::editor::FindTextureSet(texture);

    Material material;
    material.TexturePath = m_project.AssetRef(set.Albedo);
    material.NormalMapPath = m_project.AssetRef(set.Normal);
    material.MetallicMapPath = m_project.AssetRef(set.Metallic);
    material.RoughnessMapPath = m_project.AssetRef(set.Roughness);
    material.AOMapPath = m_project.AssetRef(set.AO);
    material.EmissiveMap = m_project.AssetRef(set.Emissive);
    // Карта задана — значит вид определяет она, а множитель её лишь домножает.
    // Фактор 0 при наличии карты обнулил бы её целиком, и «металл приехал без
    // металличности» выглядело бы как потеря текстуры (та же логика, что при
    // импорте материалов модели).
    if (!material.MetallicMapPath.empty()) material.Metallic = 1.0f;
    if (!material.RoughnessMapPath.empty()) material.Roughness = 1.0f;
    if (!material.EmissiveMap.empty()) material.Emissive = glm::vec3(1.0f);

    // Файл материала — РЯДОМ С КАРТАМИ и по общему корню имени: набор
    // «brick-wall_*» даёт «brick-wall.sagemat», и найти его потом можно там же,
    // где лежат сами карты.
    fs::path file = texture.parent_path() / (set.Base + ".sagemat");
    std::error_code ec;
    if (fs::exists(file, ec)) {
        // Уже есть — не перезаписываем: в нём могли поправить цвет, зеркальность
        // или подставить свою карту, и бросок текстуры не повод стирать эту
        // работу.
        const std::string ref = m_project.AssetRef(file);
        status = T("Material from the set: ") + file.filename().string() + T(" (already existed)");
        return ref;
    }
    try {
        material.SaveToFile(file.string());
    } catch (const std::exception& e) {
        LOG_ERROR("Материалы") << "Материал из набора не записан: " << e.what();
        status = T("Material from the set NOT written — details in Console");
        return {};
    }
    sage::AssetDatabase::Instance().Register(file.string(), "material");

    LOG_INFO("Материалы") << "Материал из набора " << set.Base << ": карт " << set.Found()
                          << (set.Normal.empty() ? "" : ", нормаль")
                          << (set.Metallic.empty() ? "" : ", металличность")
                          << (set.Roughness.empty() ? "" : ", шероховатость")
                          << (set.AO.empty() ? "" : ", затенение")
                          << (set.Emissive.empty() ? "" : ", свечение");
    if (set.NormalIsDirectX) {
        LOG_WARN("Материалы") << "Карта нормалей в формате DirectX (зелёный канал перевёрнут) — "
                              << "движок ждёт OpenGL; рельеф может читаться наизнанку";
    }
    for (const std::string& skipped : set.Unused) {
        LOG_INFO("Материалы") << "Карта из набора не применяется движком: " << skipped;
    }

    status = T("Material from the set: ") + std::to_string(set.Found()) + T(" maps");
    return m_project.AssetRef(file);
}

// Материал модели — сразу при её появлении в сцене.
//
// Раньше это делал ТОЛЬКО инспектор, когда модель назначали через его слот. Три
// других пути — перетаскивание в список сцены, во вьюпорт и на объект — материал
// не назначали вовсе, и модель с текстурами вставала белой болванкой. Один и тот
// же ассет выглядел по-разному в зависимости от того, каким жестом его принесли,
// и «текстуры не работают» было честным выводом из увиденного.
void EditorLayer::ReportModelMaterials(const ModelMaterialImportResult& r) {
    // РЕЗУЛЬТАТ НЕ ВЫБРАСЫВАЕМ. Раньше он именно выбрасывался, и модель,
    // приехавшая белой, не оставляла после себя ни строки состояния, ни записи
    // в логе — «не работает» приходилось проверять глазами по кадру.
    if (r.Assigned > 0) {
        SetStatusMessage(T("Model materials assigned: ") + std::to_string(r.Assigned));
    } else if (r.Parts > 0 && r.FileMaterials == 0) {
        SetStatusMessage(T("The model carries no materials — it stays white"));
    } else if (r.Parts > 0) {
        SetStatusMessage(T("Model materials NOT assigned — details in Console"));
    }
}

bool EditorLayer::AddAssetToScene(const fs::path& asset) {
    const std::string ext = sage::editor::ToLowerExt(asset);
    const std::string ref = m_project.AssetRef(asset);

    int newId = -1;
    if (ext == ".sageprefab") {
        PushUndoSnapshot();
        newId = sage::scene::InstantiatePrefab(*m_scene, sage::AssetDatabase::Instance().LocatePath(ref));
        if (newId < 0) {
            SetStatusMessage(T("The prefab could not be placed: ") + asset.filename().string());
            return true;
        }
    } else if (ModelLoader::IsSupportedModel(ext) &&
               sage::editor::modelhierarchy::PlacesAsHierarchy(ref)) {
        // Модель из нескольких узлов — деревом объектов (ModelHierarchy.h).
        PushUndoSnapshot();
        ModelMaterialImportResult report;
        newId = sage::editor::modelhierarchy::Place(m_project, *m_scene, ref, asset.stem().string(), report);
        ReportModelMaterials(report);
    } else if (ModelLoader::IsSupportedModel(ext)) {
        std::shared_ptr<Mesh> mesh = ResourceManager::Instance().GetModel(ref);
        if (!mesh) {
            SetStatusMessage(T("The model failed to load: ") + asset.filename().string() +
                             T(" — details in Console"));
            return true;
        }
        PushUndoSnapshot();
        GameObject obj = m_scene->CreateObject(asset.stem().string());
        ReportModelMaterials(SetEntityMesh(m_project, m_scene->Registry(), obj.Entity(),
                                           MeshRef::Type::Model, ref, std::move(mesh)));
        newId = obj.Id();
    } else if (ext == sage::ui::kInterfaceExtension) {
        // ИНТЕРФЕЙС — ОДНИМ ОБЪЕКТОМ со ссылкой на файл: его элементы
        // развернутся сами (sage/ui/InterfaceSource.h) и в сцену не запишутся.
        if (m_uiDocActive) return false;   // в вёрстке сцены нет — класть некуда
        PushUndoSnapshot();
        GameObject obj = m_scene->CreateEmptyObject(asset.stem().string());
        sage::ui::InterfaceComponent ic;
        ic.Source = ref;
        m_scene->Registry().emplace<sage::ui::InterfaceComponent>(obj.Entity(), ic);
        sage::ui::SyncInterfaceSources(*m_scene);
        newId = obj.Id();
    } else {
        return false;
    }

    m_selection.SetPrimary(newId);
    m_sceneDirty = true;
    UpdateWindowTitle();
    SetStatusMessage(T("Added to the scene: ") + asset.filename().string());
    return true;
}

namespace {
// Нижняя точка объекта ВМЕСТЕ С ПОТОМКАМИ, в мире: модель-дерево ставится на
// пол по своей самой низкой части, а у корня своего меша нет.
float LowestPointOf(Scene& scene, entt::entity e) {
    float lowest = std::numeric_limits<float>::max();
    std::vector<entt::entity> stack{e};
    while (!stack.empty()) {
        const entt::entity cur = stack.back();
        stack.pop_back();
        if (const MeshRendererComponent* mr = scene.Registry().try_get<MeshRendererComponent>(cur);
            mr && mr->MeshPtr) {
            const glm::mat4 w = scene.WorldMatrix(cur);
            const glm::vec3 lo = mr->MeshPtr->BoundsMin(), hi = mr->MeshPtr->BoundsMax();
            for (int c = 0; c < 8; ++c) {
                const glm::vec3 p((c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y, (c & 4) ? hi.z : lo.z);
                lowest = std::min(lowest, (w * glm::vec4(p, 1.0f)).y);
            }
        }
        if (const HierarchyComponent* h = scene.Registry().try_get<HierarchyComponent>(cur))
            for (entt::entity child : h->Children) stack.push_back(child);
    }
    return lowest == std::numeric_limits<float>::max() ? scene.WorldMatrix(e)[3].y : lowest;
}
} // namespace

bool EditorLayer::DropAssetAtViewport(const glm::mat4& view, const glm::mat4& proj, float u,
                                      float v, const fs::path& asset) {
    const std::string ext = sage::editor::ToLowerExt(asset);
    const std::string ref = m_project.AssetRef(asset);

    const bool isModel = ModelLoader::IsSupportedModel(ext);
    const bool isPrefab = ext == ".sageprefab";
    const bool isMaterial = ext == ".sagemat";
    // Текстура — тот же жест, что и материал: её роняют НА ПОВЕРХНОСТЬ, которую
    // хотят покрасить. Разница только в том, что материала ещё нет — он
    // собирается из набора карт, лежащих рядом (см. MaterialFromTextureSet).
    const bool isTexture = assetslot::Accepts(assetslot::Kind::Texture, asset);
    // Логика (скрипт, Script Graph, AI Graph) — на объект под курсором, как
    // материал: её роняют НА того, кто будет так себя вести.
    const bool isLogic = ext == ".slua" || ext == ".lua" || ext == ".sgraph" || ext == ".vgraph" || ext == ".aigraph";
    if (!isModel && !isPrefab && !isMaterial && !isTexture && !isLogic) return false;

    // Луч через точку, где отпустили кнопку. Та же математика, что у выбора
    // мышью (см. PickAtViewportWith), и это важно: место, куда встанет объект,
    // обязано совпадать с тем, по чему бы кликнули.
    const glm::vec2 ndc(u * 2.0f - 1.0f, 1.0f - v * 2.0f);
    const glm::mat4 invVP = glm::inverse(proj * view);
    glm::vec4 p0 = invVP * glm::vec4(ndc, -1.0f, 1.0f);
    glm::vec4 p1 = invVP * glm::vec4(ndc, 1.0f, 1.0f);
    const glm::vec3 ro = glm::vec3(p0) / p0.w;
    const glm::vec3 rd = glm::normalize(glm::vec3(p1) / p1.w - ro);

    // Ближайшая поверхность под курсором: и точка постановки, и объект, которому
    // достанется материал.
    float bestT = 1e30f;
    entt::entity bestEntity = entt::null;
    auto meshes = m_scene->Registry().view<IdComponent, MeshRendererComponent>();
    for (auto e : meshes) {
        Mesh* mesh = meshes.get<MeshRendererComponent>(e).MeshPtr.get();
        if (!mesh) continue;
        const glm::mat4 inv = glm::inverse(m_scene->WorldMatrix(e));
        const glm::vec3 lro = glm::vec3(inv * glm::vec4(ro, 1.0f));
        const glm::vec3 lrd = glm::vec3(inv * glm::vec4(rd, 0.0f));
        const sage::render::RayHit hit = sage::render::RayMesh(*mesh, lro, lrd);
        if (hit.Hit && hit.Distance < bestT) {
            bestT = hit.Distance;
            bestEntity = e;
        }
    }

    if (isLogic) {
        if (bestEntity == entt::null) {
            SetStatusMessage(T("Drop the script or graph on an object"));
            return true;
        }
        const int id = m_scene->Registry().get<IdComponent>(bestEntity).Id;
        if (ApplyAssetToEntity(id, asset)) m_selection.SetPrimary(id);
        return true;
    }
    if (isMaterial || isTexture) {
        // Материал ложится на то, НА ЧТО его уронили. В пустоту ронять его
        // бессмысленно — там нечего красить, и создавать ради этого объект было
        // бы сюрпризом.
        if (bestEntity == entt::null) {
            SetStatusMessage(T("Nowhere to drop the material — no object under the cursor"));
            return true;
        }
        PushUndoSnapshot();
        std::string status = T("Material assigned: ") + asset.filename().string();
        std::string useRef = ref;
        if (isTexture) {
            useRef = MaterialFromTextureSet(asset, status);
            if (useRef.empty()) {
                SetStatusMessage(status);
                return true;
            }
        }
        MeshRendererComponent& mr = m_scene->Registry().get<MeshRendererComponent>(bestEntity);
        AssignMaterial(mr, useRef, ResourceManager::Instance().GetMaterial(useRef));
        const int id = m_scene->Registry().get<IdComponent>(bestEntity).Id;
        m_selection.SetPrimary(id);
        SetStatusMessage(status);
        return true;
    }

    // Точка постановки: поверхность под курсором, а если её нет — точка на луче
    // в паре метров от камеры. Ронять в бесконечность нельзя, а «в начало
    // координат» означало бы, что объект исчез из виду.
    const bool onSurface = bestEntity != entt::null;
    glm::vec3 point = onSurface ? (ro + rd * bestT) : (ro + rd * 8.0f);
    // МИМО ОБЪЕКТОВ — НА ПОЛ. Точка «в восьми метрах по лучу» висела в
    // воздухе или уходила под землю, и первое, что делали после броска, —
    // опускали объект руками. Луч, идущий вниз, пересекает плоскость y = 0 —
    // туда и ставим (если это не дальше разумного).
    bool onGround = false;
    if (!onSurface && rd.y < -1e-4f) {
        const float t = -ro.y / rd.y;
        if (t > 0.0f && t < 500.0f) {
            point = ro + rd * t;
            onGround = true;
        }
    }

    PushUndoSnapshot();
    int newId = -1;
    if (isPrefab) {
        // Разрешённый от проекта путь (см. бросок префаба на объект выше):
        // по голой ссылке префаб находился, только если процесс случайно
        // стоял в корне проекта.
        newId = sage::scene::InstantiatePrefabAt(*m_scene, sage::AssetDatabase::Instance().LocatePath(ref),
                                                 point);
        if (newId < 0) {
            SetStatusMessage(T("The prefab could not be placed: ") + asset.filename().string());
            return true;
        }
    } else if (sage::editor::modelhierarchy::PlacesAsHierarchy(ref)) {
        // Деревом объектов (ModelHierarchy.h): корень — в точку броска, на
        // поверхность — по габаритам модели целиком.
        ModelMaterialImportResult report;
        newId = sage::editor::modelhierarchy::Place(m_project, *m_scene, ref, asset.stem().string(), report);
        ReportModelMaterials(report);
        GameObject root = m_scene->Get(newId);
        if (root.Valid()) {
            root.GetTransform().Position = point;
            if (onSurface || onGround) root.GetTransform().Position.y += point.y - LowestPointOf(*m_scene, root.Entity());
        }
    } else {
        GameObject obj = m_scene->CreateObject(asset.stem().string());
        ReportModelMaterials(SetEntityMesh(m_project, m_scene->Registry(), obj.Entity(),
                                           MeshRef::Type::Model, ref,
                                           ResourceManager::Instance().GetModel(ref)));
        // Ссылка берётся ПОСЛЕ вызова: он мог завести сущности компоненты
        // (Animation у модели со скелетом), а всякая вставка в ECS вправе
        // переселить хранилище — и ссылка, взятая раньше, стала бы чужой.
        MeshRendererComponent& mr = obj.Renderer();
        if (!mr.MeshPtr) {
            m_scene->RemoveObject(obj.Id());
            SetStatusMessage(T("The model failed to load: ") + asset.filename().string() +
                             T(" — details in Console"));
            return true;
        }
        obj.GetTransform().Position = point;
        newId = obj.Id();

        // Ставим НА поверхность, а не центром в точку попадания: иначе половина
        // модели уходит под пол, и первое, что приходится делать после
        // перетаскивания, — поднимать её вручную.
        if (onSurface || onGround) {
            const glm::vec3 bmin = mr.MeshPtr->BoundsMin();
            obj.GetTransform().Position.y -= bmin.y * obj.GetTransform().Scale.y;
        }
    }

    m_selection.SetPrimary(newId);
    m_sceneDirty = true;
    UpdateWindowTitle();
    SetStatusMessage(T("Placed in the scene: ") + asset.filename().string());
    return true;
}

// --- Рамка выделения во вьюпорте -------------------------------------------
//
// ПО ЭКРАННОЙ КОРОБКЕ, А НЕ ПО ЛУЧУ. Обводя рамкой, человек смотрит на
// картинку: «всё, что я обвёл». Проверять лучом каждый пиксель рамки — это
// сотни тысяч трассировок на один жест, и результат всё равно был бы другим:
// объект, видимый краем за чужой спиной, в рамку попадает, а в лучи — нет.
// Поэтому каждый объект проецируется в экран целиком (восемь углов его
// коробки) и сравнивается своим прямоугольником с прямоугольником рамки.
void EditorLayer::SelectInViewportRect(const glm::mat4& view, const glm::mat4& proj, float u0,
                                       float v0, float u1, float v1, bool additive) {
    const glm::vec2 rectMin(std::min(u0, u1), std::min(v0, v1));
    const glm::vec2 rectMax(std::max(u0, u1), std::max(v0, v1));
    const glm::mat4 vp = proj * view;

    // Экранный прямоугольник набора точек. Возвращает false, если объект
    // целиком ЗА камерой: точка с w <= 0 проецируется зеркально, и без этой
    // проверки предметы за спиной попадали бы в рамку перед лицом.
    auto screenBox = [&](const std::vector<glm::vec3>& pts, glm::vec2& mn, glm::vec2& mx) {
        bool any = false;
        for (const glm::vec3& p : pts) {
            const glm::vec4 clip = vp * glm::vec4(p, 1.0f);
            if (clip.w <= 1e-6f) continue;
            const glm::vec2 uv((clip.x / clip.w) * 0.5f + 0.5f, 0.5f - (clip.y / clip.w) * 0.5f);
            if (!any) { mn = mx = uv; any = true; continue; }
            mn = glm::min(mn, uv);
            mx = glm::max(mx, uv);
        }
        return any;
    };
    auto overlaps = [&](const glm::vec2& mn, const glm::vec2& mx) {
        return !(mx.x < rectMin.x || mn.x > rectMax.x || mx.y < rectMin.y || mn.y > rectMax.y);
    };

    std::vector<int> picked;
    auto meshes = m_scene->Registry().view<IdComponent, MeshRendererComponent>();
    for (auto e : meshes) {
        Mesh* mesh = meshes.get<MeshRendererComponent>(e).MeshPtr.get();
        if (!mesh) continue;
        // Выключенного в кадре НЕТ — выбирать его рамкой значит выбирать
        // вслепую: человек обводит то, что видит.
        if (m_scene->IsHidden(e)) continue;
        const glm::mat4 world = m_scene->WorldMatrix(e);
        const glm::vec3 lo = mesh->BoundsMin();
        const glm::vec3 hi = mesh->BoundsMax();
        std::vector<glm::vec3> corners;
        corners.reserve(8);
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 local((i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y,
                                  (i & 4) ? hi.z : lo.z);
            corners.push_back(glm::vec3(world * glm::vec4(local, 1.0f)));
        }
        glm::vec2 mn, mx;
        if (screenBox(corners, mn, mx) && overlaps(mn, mx))
            picked.push_back(meshes.get<IdComponent>(e).Id);
    }

    // Свет и камера — теми же маркерами, что и по клику: меша у них нет, но на
    // экране они нарисованы, и не попасть в рамку, которая их обводит, было бы
    // странно.
    auto marker = [&](entt::entity e, int id) {
        if (m_scene->IsHidden(e)) return;
        const glm::vec3 pos(m_scene->WorldMatrix(e)[3]);
        glm::vec2 mn, mx;
        if (screenBox({pos}, mn, mx) && overlaps(mn, mx)) picked.push_back(id);
    };
    auto camMarkers = m_scene->Registry().view<CameraComponent, Transform, IdComponent>();
    for (auto e : camMarkers) marker(e, camMarkers.get<IdComponent>(e).Id);
    auto lightMarkers = m_scene->Registry().view<LightComponent, Transform, IdComponent>();
    for (auto e : lightMarkers) marker(e, lightMarkers.get<IdComponent>(e).Id);

    m_selection.Set(picked, additive);
}

void EditorLayer::PickAtViewportWith(const glm::mat4& view, const glm::mat4& proj, float u, float v,
                                     bool additive) {
    // Луч из камеры через пиксель вьюпорта: unprojection ближней/дальней точек NDC.
    // Для ортогональной проекции это работает ровно так же: обе точки уходят в
    // одну сторону, просто луч получается параллельным, а не расходящимся.
    glm::vec2 ndc(u * 2.0f - 1.0f, 1.0f - v * 2.0f);
    glm::mat4 invVP = glm::inverse(proj * view);
    glm::vec4 p0 = invVP * glm::vec4(ndc, -1.0f, 1.0f);
    glm::vec4 p1 = invVP * glm::vec4(ndc, 1.0f, 1.0f);
    glm::vec3 ro = glm::vec3(p0) / p0.w;
    glm::vec3 rd = glm::normalize(glm::vec3(p1) / p1.w - ro);

    int bestId = -1;
    float bestDist = 1e30f;
    bool bestExact = false;
    auto meshes = m_scene->Registry().view<IdComponent, MeshRendererComponent>();
    for (auto e : meshes) {
        Mesh* mesh = meshes.get<MeshRendererComponent>(e).MeshPtr.get();
        if (!mesh) continue;
        if (m_scene->IsHidden(e)) continue; // в кадре его нет — и под курсором тоже
        // МИРОВАЯ матрица (учёт иерархии родителей): раньше бралась локальная —
        // дочерние сущности выделялись по неверной позиции.
        glm::mat4 inv = glm::inverse(m_scene->WorldMatrix(e));
        glm::vec3 lro = glm::vec3(inv * glm::vec4(ro, 1.0f));
        glm::vec3 lrd = glm::vec3(inv * glm::vec4(rd, 0.0f)); // без нормализации: t остаётся в масштабе мира

        sage::render::RayHit hit = sage::render::RayMesh(*mesh, lro, lrd);
        if (!hit.Hit) continue;

        // Точное попадание (по треугольнику) бьёт приблизительное (по коробке)
        // ДАЖЕ ЕСЛИ ОНО ДАЛЬШЕ. Иначе объект без копии геометрии перехватывал бы
        // выбор у соседа просто потому, что его коробка начинается раньше, —
        // а именно так пол и перекрывал всё, что на нём стоит.
        const bool better = (hit.Exact && !bestExact) ||
                            (hit.Exact == bestExact && hit.Distance < bestDist);
        if (!better) continue;
        bestDist = hit.Distance;
        bestExact = hit.Exact;
        bestId = meshes.get<IdComponent>(e).Id;
    }

    // Невидимые сущности (камера/свет) кликабельны по маленькому боксу вокруг
    // их позиции — иначе их гизмо не выбрать (меша нет).
    auto pickMarker = [&](entt::entity e, int id, const glm::vec3& pos) {
        if (m_scene->IsHidden(e)) return;
        glm::mat4 boxInv = glm::inverse(glm::translate(glm::mat4(1.0f), pos) *
                                        glm::scale(glm::mat4(1.0f), glm::vec3(0.6f)));
        glm::vec3 lro = glm::vec3(boxInv * glm::vec4(ro, 1.0f));
        glm::vec3 lrd = glm::vec3(boxInv * glm::vec4(rd, 0.0f));
        float t = RayUnitCube(lro, lrd);
        // Маркер считается ТОЧНЫМ попаданием: у света и камеры нет геометрии,
        // этот кубик и есть их единственное видимое тело, и промахнуться по
        // нему нельзя — он ровно там, где нарисован.
        if (t < 0.0f) return;
        const bool better = !bestExact || t < bestDist;
        if (!better) return;
        bestDist = t;
        bestExact = true;
        bestId = id;
    };
    // ВСЕ, У КОГО ЕСТЬ ЗНАЧОК В КАДРЕ. Камера и свет были кликабельны и раньше,
    // а эмиттер частиц, зонд отражений и источник звука — нет: в кадре они
    // нарисованы значком, но щелчок по нему проваливался сквозь. Выбрать их
    // можно было только в иерархии, то есть значок обманывал.
    auto pickMarkerView = [&](auto view) {
        for (auto e : view) {
            // У объекта с мешем значка нет (см. ViewportPanel) — и лишней
            // коробки вокруг него быть не должно: она перехватывала бы выбор у
            // самой модели.
            if (const MeshRendererComponent* mr =
                    m_scene->Registry().try_get<MeshRendererComponent>(e)) {
                if (mr->Ref.type != MeshRef::Type::None && mr->MeshPtr) continue;
            }
            pickMarker(e, view.template get<IdComponent>(e).Id,
                       glm::vec3(m_scene->WorldMatrix(e)[3]));
        }
    };
    entt::registry& reg = m_scene->Registry();
    pickMarkerView(reg.view<CameraComponent, Transform, IdComponent>());
    pickMarkerView(reg.view<LightComponent, Transform, IdComponent>());
    pickMarkerView(reg.view<ParticleEmitterComponent, Transform, IdComponent>());
    pickMarkerView(reg.view<ReflectionProbeComponent, Transform, IdComponent>());
    pickMarkerView(reg.view<AudioSourceComponent, Transform, IdComponent>());

    // ПИПЕТКА СЛОТА ОБЪЕКТА: щелчок в сцене назначает объект полю, а не
    // выбирает его — иначе инспектор переключился бы на щёлкнутый объект, и
    // поле, которое заполняли, пропало бы с экрана.
    if (objectslot::Picking()) {
        if (bestId != -1) objectslot::Deliver(bestId);
        return;
    }

    // Ctrl-клик (additive): добавить/убрать попадание из набора (клик по пустоте
    // ничего не меняет). Обычный клик: одиночный выбор (мимо всех — снять).
    if (additive) {
        if (bestId != -1) m_selection.Toggle(bestId);
    } else {
        m_selection.SetPrimary(bestId);
    }
}
