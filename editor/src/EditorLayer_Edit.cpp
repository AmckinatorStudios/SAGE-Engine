
// ---------------------------------------------------------------------------
// EditorLayer — правка сцены: отмена, выделение, объекты.
//
// Отмена и повтор, выделение, создание и удаление объектов, префабы,
// выравнивание и подгонка камеры. Связывает их одно: каждое такое действие
// МЕНЯЕТ ДОКУМЕНТ и потому обязано попасть в историю отмены. Держать их рядом
// — единственный способ не забыть про снимок в новом действии.
//
// Часть класса EditorLayer: объявления методов остались в EditorLayer.h, здесь
// только тела. Разбит он ровно потому, что дорос до двух с половиной тысяч
// строк, в которых рядом лежали сборка игры, отмена правки и раскладка окон —
// три области, у которых нет ничего общего, кроме имени класса.
// ---------------------------------------------------------------------------
#include "sage/scene/CharacterFit.h"
#include "EditorLayer.h"
#include "sage/ui/InterfaceSource.h"

#include "sage/scripting/ScriptFields.h"

#include <fstream>

#include "sage/vars/ScriptVars.h"
#include "sage/vars/VarsComponent.h"
#include "sage/assets/Pack.h"

#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <algorithm>
#include <unordered_set>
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
#include "sage/scene/CopyName.h"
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


// Публичные переменные объекта = ЕГО значения + ОБЪЯВЛЕНИЕ его скрипта.
//
// Читается перед показом секции, каждый кадр показа. Дорого ли это: файл
// скрипта — это килобайты, разбор — один проход по строке, и делается он
// только пока секция открыта у ВЫБРАННОГО объекта. Кэш здесь был бы вреднее:
// .lua правят снаружи редактора (в чужом редакторе, git-ом), и переменная,
// добавленная минуту назад, обязана появиться сама — а не после
// переназначения файла, о котором никто не догадается.
void EditorLayer::MergeScriptVars(GameObject object) {
    if (!object.Valid()) return;
    entt::registry& reg = m_scene->Registry();
    ScriptComponent* sc = reg.try_get<ScriptComponent>(object.Entity());
    if (!sc) return;
    // Каждый скрипт — со СВОИМ объявлением и в свою таблицу: одноимённые
    // переменные двух скриптов — разные настройки.
    for (ScriptEntry& entry : sc->Scripts) {
        if (entry.Path.empty()) continue;
        // Путь в сцене относителен корню проекта — тем же способом, каким его
        // разрешают меш, материал и текстура.
        std::filesystem::path full = entry.Path;
        if (full.is_relative() && m_project.Loaded()) full = m_project.Dir() / full;
        std::error_code ec;
        // Файла нет — значения не трогаем: его могли временно убрать или
        // переименовать, и настройка должна дожить до его возвращения.
        if (!std::filesystem::exists(full, ec)) continue;

        std::ifstream in(full, std::ios::binary);
        if (!in) continue;
        const std::string source((std::istreambuf_iterator<char>(in)),
                                 std::istreambuf_iterator<char>());

        // Поля объявляет САМ СКРИПТ, на своём языке; редактор только спрашивает
        // (см. sage/scripting/ScriptFields.h) — про Lua он не знает ничего.
        // Пустое объявление тоже сливается: скрипт, убравший ВСЕ переменные,
        // иначе оставлял бы их в инспекторе как действующие. Значения при
        // этом не стираются, а гаснут (Var::Declared) — и вернутся, если
        // переменную объявят снова.
        const sage::vars::Table declaration = sage::scripting::ParseFields(entry.Path, source);
        // Ошибки аннотаций (`---@export_range` с одним числом и т.п.) — в
        // консоль и «Проблемы»: один раз на изменённый текст, а не каждый кадр.
        sage::scripting::ReportFieldProblems(entry.Path, source);

        // Значения ЭТОГО объекта живут в самом компоненте скрипта: они объявлены
        // скриптом и принадлежат паре «объект + скрипт». Слияние сохраняет уже
        // расставленные настройки и добавляет новые со значением по умолчанию
        // (см. Table::MergeDeclaration).
        entry.Fields.MergeDeclaration(declaration);
    }
}

// Стопки снимков и их правила живут в EditorHistory — здесь остаётся только
// то, чего история про редактор знать не должна: что Play-режим её отключает
// и что после удавшейся записи сцена считается изменённой (звёздочка в
// заголовке окна).
void EditorLayer::PushUndoSnapshot() {
    m_history.SetEnabled(!InPlayMode()); // правки в Play эфемерны — Stop их откатит
    if (m_history.Push()) MarkSceneDirty();
}

void EditorLayer::ApplyUndoableChange(const std::function<bool()>& change) {
    m_history.SetEnabled(!InPlayMode());
    if (m_history.Apply(change)) MarkSceneDirty();
}

void EditorLayer::CommitPendingSnapshot() {
    m_history.SetEnabled(!InPlayMode());
    if (m_history.CommitPending()) MarkSceneDirty();
}

// Одна запись undo на всё перетаскивание DragFloat/набор текста: состояние
// «до» запоминается на активации виджета, в стек уходит на завершении правки.
void EditorLayer::TrackLastImGuiItem() {
    if (InPlayMode()) return;
    if (ImGui::IsItemActivated()) m_history.CapturePending();
    if (ImGui::IsItemDeactivatedAfterEdit()) CommitPendingSnapshot();
}

void EditorLayer::MarkSceneDirty() {
    m_sceneDirty = true;
    UpdateWindowTitle();
}

void EditorLayer::Undo() {
    m_history.SetEnabled(!InPlayMode());
    if (m_history.Undo()) MarkSceneDirty();
}

void EditorLayer::Redo() {
    m_history.SetEnabled(!InPlayMode());
    if (m_history.Redo()) MarkSceneDirty();
}

// ============================================================================
//  Сущности
// ============================================================================


// Готовый элемент интерфейса по имени пресета. Значения подобраны так, чтобы
// созданный элемент был СРАЗУ ВИДЕН и сразу делал то, что обещает названием:
// кнопка ловит мышь, полоса заполнена наполовину, поле ввода имеет подсказку.
// Ноль в размере или прозрачный цвет по умолчанию означали бы, что человек
// создал элемент и не увидел ничего.
GameObject EditorLayer::CreateUIEntity(const std::string& preset) {
    // ПУСТОЙ объект: элемент интерфейса рисует система UI, а не меш. С
    // CreateObject у каждой кнопки и надписи висел компонент «Меш» с моделью,
    // цветом и тенями — настройками, которых у прямоугольника на экране нет.
    GameObject obj = m_scene->CreateEmptyObject(preset);
    entt::registry& reg = m_scene->Registry();

    // Новый элемент становится ДОЧЕРНИМ к выделенному элементу интерфейса.
    //
    // Интерфейс собирается из вложенных прямоугольников: панель, а в ней
    // надпись, кнопка и полоса. Раньше каждый созданный элемент вставал в
    // корень, то есть отсчитывался от края ЭКРАНА, и собрать панель означало
    // создать элементы, а потом перетащить каждый в иерархии на панель, помня,
    // что до этого они лежали не там. Самый частый шаг верстки требовал
    // отдельного ручного действия — и именно это ощущается как «неудобно
    // прикреплять».
    entt::entity parent = entt::null;
    if (m_selection.Primary() >= 0) {
        GameObject sel = m_scene->Get(m_selection.Primary());
        // Детей держат только контейнеры: выделена кнопка — новый элемент
        // встаёт рядом с ней, в её контейнер.
        if (sel.Valid() && sage::ui::IsElement(reg, sel.Entity()))
            parent = sage::ui::HoldsChildren(reg, sel.Entity()) ? sel.Entity()
                                                                : m_scene->ParentOf(sel.Entity());
        // Выбран сам интерфейс — новый элемент становится его КОРНЕМ: ровно
        // это и значит «создать элемент в этом интерфейсе».
        else if (sel.Valid() && reg.all_of<sage::ui::InterfaceComponent>(sel.Entity()))
            parent = sel.Entity();
    }

    // НОВЫЙ ЭЛЕМЕНТ ПОПАДАЕТ В ТЕКУЩИЙ ИНТЕРФЕЙС, а не в корень сцены.
    //
    // Элемент принадлежит интерфейсу (sage/ui/components/InterfaceComponent.h),
    // и созданный мимо него не виден ни в дереве вёрстки, ни на холсте: он
    // относится к другому экрану — к «без интерфейса». Со стороны это выглядит
    // как «создал элемент, а его нет».
    if (parent == entt::null) {
        if (m_currentInterface > 0) {
            GameObject iface = m_scene->Get(m_currentInterface);
            if (iface.Valid() && reg.all_of<sage::ui::InterfaceComponent>(iface.Entity()))
                parent = iface.Entity();
        }
        // Интерфейса нет вовсе — заводим: первый же созданный элемент обязан
        // где-то жить, и требовать «сначала создайте интерфейс» значит
        // требовать знания устройства там, где человек просто нажал «кнопка».
        if (parent == entt::null && m_workspace == EditorWorkspace::Interface &&
            m_currentInterface != 0) {
            GameObject iface = m_scene->CreateEmptyObject("Interface");
            reg.emplace<sage::ui::InterfaceComponent>(iface.Entity());
            m_currentInterface = iface.Id();
            parent = iface.Entity();
        }
    }
    // Всё содержимое интерфейса лежит в ГЛАВНОМ КОНТЕЙНЕРЕ (sage/ui/Interface.h):
    // «в интерфейс» значит в него, а не вторым корнем рядом.
    if (parent != entt::null && reg.all_of<sage::ui::InterfaceComponent>(parent))
        if (const entt::entity main = sage::ui::MainContainer(*m_scene, parent); main != entt::null)
            parent = main;
    // Внутрь развёрнутой из файла копии не кладут: её содержимое принадлежит
    // файлу и правится в пространстве «Интерфейс».
    if (parent != entt::null && sage::ui::IsInstancePart(*m_scene, parent)) parent = entt::null;
    if (parent != entt::null) m_scene->SetParent(obj.Entity(), parent);

    // Что именно значит «кнопка» или «полоса», знает ДВИЖОК (sage/ui/UIPresets.h).
    // Раньше это знание жило только здесь, и получить кнопку можно было лишь
    // мышью в редакторе: скрипт, собирающий интерфейс на лету, повторял те же
    // семь присваиваний у себя.
    // Через СЦЕНУ: у заготовок есть дети (надпись на кнопке — отдельный
    // объект), а создать объект и назначить родителя умеет только сцена.
    if (!sage::ui::ApplyPreset(*m_scene, obj.Entity(), preset)) {
        // Имени заготовки нет. Раньше это РОНЯЛО РЕДАКТОР: заготовка не
        // применялась, компонента Transform у объекта не появлялось, а строчкой
        // ниже его брали через get<> — обращение к несуществующему компоненту,
        // то есть падение без единого сообщения. Достаточно было опечатки в
        // имени — в плагине, в скрипте или в самом редакторе.
        //
        // Пустой объект в сцене после отказа тоже не нужен: он ничего не
        // рисует, и человек получил бы «создалось что-то невидимое».
        LOG_ERROR("Editor") << "Заготовка интерфейса неизвестна: '" << preset
                            << "' — элемент не создан";
        m_scene->RemoveObject(obj.Id());
        return GameObject{};
    }
    // Новый элемент появляется в центре родителя: у края экрана его легко не
    // заметить и решить, что «ничего не создалось».
    sage::ui::Element& xf = reg.get<sage::ui::Element>(obj.Entity());
    xf.Anchor = UIAnchor::Center;
    xf.Position = glm::vec2(0.0f, 0.0f);

    return obj;
}

GameObject EditorLayer::CreateCubeEntity(const std::string& name) {
    return CreatePrimitiveEntity(name, MeshRef::Type::Cube);
}

GameObject EditorLayer::CreatePrimitiveEntity(const std::string& name, MeshRef::Type type) {
    GameObject obj = m_scene->CreateObject(name);
    MeshRendererComponent& mr = obj.Renderer();
    mr.Ref = MeshRef{type, ""};
    mr.MeshPtr = ResourceManager::Instance().GetPrimitive(type);
    return obj;
}

// --- Создание по каталогу ---------------------------------------------------
//
// ОДНО МЕСТО НА ВСЕ МЕНЮ. Пункты «создать» жили в двух списках сразу — в меню
// «Объект» и под правой кнопкой в иерархии, — и списки эти расходились: под
// правой кнопкой были только «пустой» и «куб». Теперь оба меню рисуют общий
// каталог (editor/src/ObjectCatalog.h) и зовут сюда с его ключом.
//
// ШАБЛОН, А НЕ ГОЛЫЙ КОМПОНЕНТ. Каждый пункт даёт предмет, с которым уже можно
// работать: у падающего ящика есть масса и коллайдер, у прожектора — поворот
// вниз, у персонажа — капсула нужного роста. Пункт, после которого надо
// открыть инспектор и что-то донастроить, чтобы вообще увидеть результат,
// читается как несработавшая кнопка.
int EditorLayer::CreateCatalogObject(const std::string& id) {
    entt::registry& reg = m_scene->Registry();

    // Готовый объект: снимок для отмены уже сделан, осталось выделить и
    // отметить сцену изменённой.
    auto done = [&](GameObject obj) {
        m_selection.SetPrimary(obj.Id());
        m_sceneDirty = true;
        return obj.Id();
    };

    if (id == "empty") {
        PushUndoSnapshot();
        return done(m_scene->CreateEmptyObject("Empty"));
    }

    // --- Формы ---
    if(id=="shape.terrain") {
        PushUndoSnapshot();
        auto obj=m_scene->CreateObject("Terrain");
        obj.Renderer().Ref.type=MeshRef::Type::Terrain;
        sage::ecs::RefreshTerrainMesh(obj.Renderer());
        auto& reg=m_scene->Registry();
        reg.emplace<ColliderComponent>(obj.Entity()).Shape=sage::physics::ShapeType::Mesh;
        reg.emplace<RigidBodyComponent>(obj.Entity()).Type=sage::physics::BodyType::Static;
        return done(obj);
    }
    struct ShapeEntry { const char* Id; const char* Name; MeshRef::Type Type; };
    static const ShapeEntry kShapes[] = {
        {"shape.cube",     "Cube",     MeshRef::Type::Cube},
        {"shape.sphere",   "Sphere",   MeshRef::Type::Sphere},
        {"shape.plane",    "Plane",    MeshRef::Type::Plane},
        {"shape.cylinder", "Cylinder", MeshRef::Type::Cylinder},
        {"shape.cone",     "Cone",     MeshRef::Type::Cone},
        {"shape.capsule",  "Capsule",  MeshRef::Type::Capsule},
    };
    for (const ShapeEntry& sh : kShapes) {
        if (id != sh.Id) continue;
        PushUndoSnapshot();
        return done(CreatePrimitiveEntity(sh.Name, sh.Type));
    }

    // --- Свет ---
    // Прожектор смотрит ВНИЗ, солнце — наискось: свет, созданный «в никуда»,
    // выглядит как свет, который не работает.
    struct LightEntry {
        const char* Id; const char* Name; LightComponent::Type Kind;
        glm::vec3 Position; glm::vec3 Rotation; glm::vec3 Color; float Intensity;
    };
    static const LightEntry kLights[] = {
        {"light.point", "Light", LightComponent::Type::Point,
         {0.0f, 2.5f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, 1.0f},
        {"light.spot", "Spotlight", LightComponent::Type::Spot,
         {0.0f, 5.0f, 0.0f}, {-90.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, 4.0f},
        {"light.sun", "Sun", LightComponent::Type::Directional,
         {0.0f, 10.0f, 0.0f}, {-55.0f, -25.0f, 0.0f}, {1.0f, 0.95f, 0.85f}, 1.0f},
        // Панель над полом лицом вниз — как светильник на потолке.
        {"light.area", "Area Light", LightComponent::Type::Area,
         {0.0f, 3.0f, 0.0f}, {-90.0f, 0.0f, 0.0f}, {1.0f, 0.97f, 0.92f}, 4.0f},
    };
    for (const LightEntry& l : kLights) {
        if (id != l.Id) continue;
        PushUndoSnapshot();
        // Свет не рисуется мешем — объект пустой: секция «Меш» у лампы
        // предлагала бы ей модель, цвет и тени, которых у света нет.
        GameObject obj = m_scene->CreateEmptyObject(l.Name);
        obj.GetTransform().Position = l.Position;
        obj.GetTransform().Rotation = l.Rotation;
        LightComponent lc;
        lc.Kind = l.Kind;
        lc.Color = l.Color;
        lc.Intensity = l.Intensity;
        reg.emplace<LightComponent>(obj.Entity(), lc);
        return done(obj);
    }

    // --- Камера ---
    if (id == "camera.game") {
        PushUndoSnapshot();
        GameObject obj = m_scene->CreateEmptyObject("Camera");
        // Камера встаёт ТУДА, ОТКУДА СЕЙЧАС СМОТРЯТ. Созданная в начале
        // координат, она чаще всего оказывалась внутри пола, и панель Game
        // показывала темноту — «камера не работает».
        obj.GetTransform().Position = m_camera.Position;
        // Углы — общей функцией движка (соглашение об осях — в Transform.h).
        obj.GetTransform().Rotation = sage::ecs::EulerFromForward(m_camera.Front);
        reg.emplace<CameraComponent>(obj.Entity());
        return done(obj);
    }

    // --- Физика ---
    if (id == "physics.box") {
        PushUndoSnapshot();
        GameObject obj = CreatePrimitiveEntity("Crate", MeshRef::Type::Cube);
        obj.GetTransform().Position = {0.0f, 4.0f, 0.0f};
        RigidBodyComponent rb;
        rb.Type = sage::physics::BodyType::Dynamic;
        reg.emplace<RigidBodyComponent>(obj.Entity(), rb);
        reg.emplace<ColliderComponent>(obj.Entity());
        return done(obj);
    }
    if (id == "physics.platform") {
        PushUndoSnapshot();
        GameObject obj = CreatePrimitiveEntity("Platform", MeshRef::Type::Cube);
        // Плита, а не куб: половинные размеры коллайдера умножаются на масштаб
        // (см. PhysicsComponents.h), поэтому форма совпадает с видимой без
        // отдельной настройки.
        obj.GetTransform().Scale = {6.0f, 0.5f, 6.0f};
        obj.GetTransform().Position = {0.0f, -0.25f, 0.0f};
        RigidBodyComponent rb;
        rb.Type = sage::physics::BodyType::Static;
        reg.emplace<RigidBodyComponent>(obj.Entity(), rb);
        reg.emplace<ColliderComponent>(obj.Entity());
        return done(obj);
    }
    if (id == "physics.trigger") {
        PushUndoSnapshot();
        // Зона НЕВИДИМА — меша у неё нет вовсе. Гизмо коллайдера редактор
        // рисует и без него, а модель у триггера означала бы, что игрок видит
        // границу, которую видеть не должен.
        GameObject obj = m_scene->CreateEmptyObject("Trigger");
        obj.GetTransform().Position = {0.0f, 1.0f, 0.0f};
        RigidBodyComponent rb;
        rb.Type = sage::physics::BodyType::Static;
        rb.Sensor = true; // пропускает сквозь себя, но сообщает о входе и выходе
        reg.emplace<RigidBodyComponent>(obj.Entity(), rb);
        ColliderComponent col;
        col.HalfExtents = {1.0f, 1.0f, 1.0f};
        reg.emplace<ColliderComponent>(obj.Entity(), col);
        return done(obj);
    }
    if (id == "physics.character") {
        PushUndoSnapshot();
        // КАПСУЛОЙ, а не цилиндром: капсулой персонажа считает и физика (см.
        // ShapeType::Capsule), и видимое тело обязано совпадать с тем, чем он
        // сталкивается, — иначе высоту настраивают в двух местах, сверяя на глаз.
        GameObject obj = CreatePrimitiveEntity("Character", MeshRef::Type::Capsule);
        // МАСШТАБ СЧИТАЕТСЯ ОТ РАЗМЕРА КАПСУЛЫ, а не переписан на глаз.
        //
        // Капсула движка — диаметр 1, высота 2 (те же числа, что у коллайдера;
        // см. BuildCapsule). Контроллер по умолчанию — радиус 0.35 и высота
        // 1.8, то есть 0.7 в ширину. Отсюда масштаб: 0.7 по ширине и 0.9 по
        // высоте.
        //
        // Стояло {0.7, 1.8, 0.7} при капсуле шириной 0.5 — персонаж рисовался
        // 0.35 в ширину, ВДВОЕ ТОНЬШЕ своей физической капсулы. Именно то
        // расхождение, ради устранения которого капсулу и заводили.
        const CharacterControllerComponent shape;
        obj.GetTransform().Scale = {shape.Radius * 2.0f, shape.Height * 0.5f, shape.Radius * 2.0f};
        obj.GetTransform().Position = {0.0f, shape.Height * 0.5f, 0.0f};
        reg.emplace<CharacterControllerComponent>(obj.Entity());
        // Подошвы — на низ капсулы: точка объекта у неё в центре, и без этого
        // персонаж из каталога стоял наполовину в полу.
        sage::scene::FitCharacterToMesh(reg, obj.Entity());
        return done(obj);
    }

    // --- Эффекты ---
    if (id == "fx.probe") {
        PushUndoSnapshot();
        GameObject obj = m_scene->CreateEmptyObject("Reflection Probe");
        obj.GetTransform().Position = {0.0f, 2.0f, 0.0f};
        reg.emplace<ReflectionProbeComponent>(obj.Entity());
        return done(obj);
    }

    // Частицы: нейтральный эмиттер — дальше его настраивают в инспекторе.
    // Старые ключи «fx.particles.*» (сохранённые избранные, шаблоны) ведут сюда же.
    if (id == "fx.particles" || id.rfind("fx.particles.", 0) == 0) {
        PushUndoSnapshot();
        GameObject obj = m_scene->CreateEmptyObject("Particles");
        obj.GetTransform().Position = {0.0f, 0.5f, 0.0f};
        reg.emplace<ParticleEmitterComponent>(obj.Entity());
        return done(obj);
    }

    // --- Звук и логика ---
    if (id == "audio.source") {
        PushUndoSnapshot();
        GameObject obj = m_scene->CreateEmptyObject("Sound");
        reg.emplace<AudioSourceComponent>(obj.Entity());
        return done(obj);
    }
    if (id == "logic.script") {
        PushUndoSnapshot();
        // Скрипт прикрепляется ПУСТЫМ слотом: подставленный путь к
        // демонстрационному скрипту движка в чужом проекте не существует, и
        // объект приезжал бы уже сломанным.
        GameObject obj = m_scene->CreateEmptyObject("Script Object");
        reg.emplace<ScriptComponent>(obj.Entity());
        return done(obj);
    }

    // --- Анимация ---
    if (id == "anim.model") {
        PushUndoSnapshot();
        // Меш пустой — модель выберут в инспекторе. Без модели анимация
        // показывает встроенный демо-скелет с клипом «Wave», и во вьюпорте
        // сразу видно, что скиннинг работает.
        GameObject obj = m_scene->CreateObject("Animated Model");
        reg.emplace<AnimationComponent>(obj.Entity());
        return done(obj);
    }

    // --- Интерфейс ---
    // В сцене интерфейс — один объект со ссылкой на файл .sageui. Файл
    // создаётся кнопкой инспектора «Создать и открыть» (или выбирается слотом),
    // а элементы — в пространстве «Интерфейс».
    if (id == "ui.interface") {
        PushUndoSnapshot();
        GameObject obj = m_scene->CreateEmptyObject("Interface");
        reg.emplace<sage::ui::InterfaceComponent>(obj.Entity());
        return done(obj);
    }

    // Неизвестный ключ — это опечатка в каталоге, а не действие пользователя.
    // Молчать нельзя: пункт меню внешне сработал бы и не сделал ничего.
    LOG_WARN("Editor") << "Каталог объектов: неизвестный ключ — " << id;
    return -1;
}

namespace {
// Копирует компонент T с сущности src на copy, если он есть. Дубликат должен
// нести ВСЕ движковые компоненты — раньше копировались только Script/Camera, и
// дубликат света/физического тела/эмиттера молча терял суть оригинала.
template <typename T>
void CopyComponentIfPresent(GameObject& src, GameObject& copy) {
    if (const T* c = src.Registry()->try_get<T>(src.Entity())) {
        copy.Registry()->emplace_or_replace<T>(copy.Entity(), *c);
    }
}
} // namespace

namespace {
// Копирование сущностей и поддеревьев переехало в движок (sage/scene/Prefab.h):
// ровно то же самое нужно игре, а жило оно здесь, в безымянном пространстве
// имён редактора, и потому было недоступно никому, кроме него. Здесь остались
// короткие псевдонимы, чтобы не править два десятка мест вызова.
using sage::scene::CopyAllComponents;
using sage::scene::CopySubtree;
} // namespace

// Копирует одну сущность (без детей) со всеми компонентами; сдвиг, чтобы копия
// не сливалась с оригиналом. Возвращает копию.
GameObject EditorLayer::DuplicateEntity(GameObject src) {
    // ПОДДЕРЕВО, а не одна сущность. Копировались только компоненты выбранного
    // объекта, и его потомки в копию не попадали: Ctrl+D на панели интерфейса
    // давал панель БЕЗ надписи, на двери — дверь без ручки, на составном
    // персонаже — один корень. Заметить это можно было только по тому, что
    // копия «пустая», а причина не видна нигде.
    //
    // Заодно копирование поддерева переписывает ссылки внутрь копии
    // (см. sage::scene::CopySubtree): дубликат двери открывается СВОЕЙ кнопкой.
    GameObject copy = CopySubtree(*m_scene, src.Entity(), *m_scene, entt::null);
    // ИМЯ КОПИИ — КОРОТКОЕ НА ЛЮБОЙ ГЛУБИНЕ. Раньше к имени просто дописывалось
    // « Copy», и копия копии становилась «Куб Copy Copy»: через пять нажатий
    // Ctrl+D имя переставало помещаться в строку списка (см. CopyName.h).
    copy.SetName(sage::scene::CopyName(src.Name(), [this](const std::string& name) {
        return m_scene->FindByName(name).Valid();
    }));
    copy.GetTransform().Position.x += 0.5f;
    return copy;
}

namespace {
// Что нельзя удалить и продублировать: главный контейнер интерфейса (он один
// на интерфейс и задаёт его область) и копию интерфейса, развёрнутую из файла
// (она принадлежит файлу — правят её в пространстве «Интерфейс»).
bool Untouchable(Scene& scene, entt::entity e) {
    return sage::ui::IsMainContainer(scene, e) || sage::ui::IsInstancePart(scene, e);
}
} // namespace

void EditorLayer::DuplicateSelected() {
    if (m_selection.Empty()) return;
    std::unordered_set<int> candidates;
    for (int id : m_selection.All())
        if (GameObject o = m_scene->Get(id); o.Valid() && !Untouchable(*m_scene, o.Entity())) candidates.insert(id);
    if (candidates.empty()) return;
    // Сначала определяем корни, не меняя сцену: выбранный предок уже копирует
    // всё поддерево, включая потомков через невыбранные промежуточные узлы.
    std::vector<int> roots;
    for (int id : m_selection.All()) {
        if (candidates.count(id) == 0) continue;
        bool carried = false;
        for (entt::entity parent = m_scene->ParentOf(m_scene->Get(id).Entity());
             parent != entt::null; parent = m_scene->ParentOf(parent)) {
            const auto* parentId = m_scene->Registry().try_get<IdComponent>(parent);
            if (parentId && candidates.count(parentId->Id) != 0) {
                carried = true;
                break;
            }
        }
        if (!carried) roots.push_back(id);
    }
    PushUndoSnapshot();
    std::vector<int> copies;
    for (int id : roots) {
        GameObject src = m_scene->Get(id);
        entt::entity parent = m_scene->ParentOf(src.Entity()); // копия остаётся у того же родителя
        GameObject copy = DuplicateEntity(src);
        if (parent != entt::null) m_scene->SetParent(copy.Entity(), parent);
        copies.push_back(copy.Id());
    }
    m_selection.Set(copies);
}

namespace {
// Сколько сущностей под этой в иерархии. Нужно ровно для одного: сказать
// человеку в вопросе, СКОЛЬКО он на самом деле удаляет.
int CountDescendants(Scene& scene, entt::entity e) {
    const HierarchyComponent* h = scene.Registry().try_get<HierarchyComponent>(e);
    if (!h) return 0;
    int n = 0;
    for (entt::entity kid : h->Children) {
        if (!scene.Registry().valid(kid)) continue;
        n += 1 + CountDescendants(scene, kid);
    }
    return n;
}
} // namespace

void EditorLayer::DeleteSelected() {
    int count = 0;
    std::string firstName;
    std::vector<int> victims;
    for (int id : m_selection.All()) {
        GameObject o = m_scene->Get(id);
        if (!o.Valid() || Untouchable(*m_scene, o.Entity())) continue;
        if (count == 0) firstName = o.Name();
        ++count;
        victims.push_back(id);
    }
    if (count == 0) return;

    // Спрашиваем — и считаем ПОДДЕРЕВО, а не только выделенное: удаление
    // родителя уносит детей, и человек, выделивший одну строку в иерархии,
    // сплошь и рядом не помнит, сколько под ней.
    int withChildren = 0;
    for (int id : victims) withChildren += 1 + CountDescendants(*m_scene, m_scene->Get(id).Entity());

    std::string message;
    if (count == 1) {
        message = T("Delete \u00ab") + firstName + "»?";
        if (withChildren > 1)
            message += T("\nTogether with its children that is ") + std::to_string(withChildren) + T(" entities.");
    } else {
        message = T("Delete the selected objects (") + std::to_string(count) + ")?";
        if (withChildren > count)
            message += T("\nTogether with its children that is ") + std::to_string(withChildren) + T(" entities.");
    }
    message += T("\nCtrl+Z undoes this.");

    m_confirm.Ask("delete-entity", T("Deleting an object"), message, [this, victims]() {
        PushUndoSnapshot();
        for (int id : victims)
            if (m_scene->Get(id).Valid()) m_scene->RemoveObject(id); // удаляет и поддерево
        m_selection.Clear();
    });
}

// Замок запоминает ТО, ЧТО ПОКАЗАНО СЕЙЧАС, в момент запирания — и держит,
// пока его не откроют или не сменят документ. Хранится идентификатор, а не
// GameObject: откат той же сцены может заменить объекты в памяти. При открытии
// другой сцены замок сбрасывается: её ID могут совпадать с прежними.
// Правила выделения и замка живут в EditorSelection — здесь остаётся только
// связь со сценой и панелью ассетов, про которые выделение не знает.
void EditorLayer::SetInspectorLocked(bool locked) {
    if (locked) m_selection.Lock(m_selection.Primary(), m_assets.Selected());
    else m_selection.Unlock();
}

GameObject EditorLayer::InspectedObject() {
    if (!m_selection.Locked()) return SelectedObject();
    // Запертый объект мог исчезнуть при откате той же сцены или удалении.
    return m_scene ? m_scene->Get(m_selection.LockedEntityId()) : GameObject{};
}

// ============================================================================
//  Префабы — переиспользуемые сущности-поддеревья (.sageprefab). Формат —
//  та же JSON-сериализация, что у сцен: префаб = мини-сцена с одним корнем.
// ============================================================================
bool EditorLayer::SaveSelectedAsPrefab(const fs::path& path, std::string& err) {
    if (!CanSaveSceneDocument()) {
        err = T("Stop Play and restore the scene before saving a prefab");
        SetStatusMessage(err);
        return false;
    }
    GameObject root = m_scene->Get(m_selection.Primary());
    if (!root.Valid()) { err = T("nothing selected"); return false; }
    if (!sage::scene::SavePrefab(*m_scene, root.Entity(), path.string(), err)) return false;
    SetStatusMessage(T("Prefab saved: ") + path.filename().string());
    return true;
}

fs::path EditorLayer::SaveObjectAsPrefab(int objectId, const fs::path& folder, std::string& err) {
    if (!CanSaveSceneDocument()) {
        err = T("Stop Play and restore the scene before saving a prefab");
        SetStatusMessage(err);
        return {};
    }
    GameObject root = m_scene->Get(objectId);
    if (!root.Valid()) {
        err = T("the object is gone");
        return {};
    }
    // Имя файла — имя объекта, без символов, запрещённых в именах файлов
    // Windows; занятое — с номером, а не поверх: перетаскивание не имеет права
    // молча затереть чужой префаб.
    std::string base = root.Name().empty() ? std::string("Prefab") : root.Name();
    for (char& c : base)
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
            c == '|')
            c = '_';
    std::error_code ec;
    fs::path path = folder / sage::PathFromUtf8(base + ".sageprefab");
    for (int n = 2; fs::exists(path, ec) && n < 1000; ++n)
        path = folder / sage::PathFromUtf8(base + " " + std::to_string(n) + ".sageprefab");
    if (!sage::scene::SavePrefab(*m_scene, root.Entity(), sage::PathToUtf8(path), err)) return {};
    SetStatusMessage(T("Prefab saved: ") + sage::PathToUtf8(path.filename()));
    return path;
}

int EditorLayer::InstantiatePrefab(const fs::path& path) {
    PushUndoSnapshot();
    const int rootId = sage::scene::InstantiatePrefab(*m_scene, path.string());
    if (rootId != -1) m_selection.SetPrimary(rootId);
    return rootId;
}

// ============================================================================
//  Инструменты над выделением
// ============================================================================

namespace {

// Мировой AABB одной сущности: восемь углов локальной коробки через мировую
// матрицу. Не «центр ± радиус»: при повороте коробка перестаёт быть выровненной
// по осям, и охватывающая её мировая коробка строится только по углам.
bool EntityWorldBounds(Scene& scene, entt::entity e, glm::vec3& lo, glm::vec3& hi) {
    const MeshRendererComponent* mr = scene.Registry().try_get<MeshRendererComponent>(e);
    if (!mr || !mr->MeshPtr) return false;
    const glm::vec3 bmin = mr->MeshPtr->BoundsMin();
    const glm::vec3 bmax = mr->MeshPtr->BoundsMax();
    const glm::mat4 world = scene.WorldMatrix(e);
    bool any = false;
    for (int c = 0; c < 8; ++c) {
        const glm::vec3 corner((c & 1) ? bmax.x : bmin.x, (c & 2) ? bmax.y : bmin.y,
                               (c & 4) ? bmax.z : bmin.z);
        const glm::vec3 w = glm::vec3(world * glm::vec4(corner, 1.0f));
        lo = any ? glm::min(lo, w) : w;
        hi = any ? glm::max(hi, w) : w;
        any = true;
    }
    return any;
}

} // namespace

bool EditorLayer::SelectionBounds(glm::vec3& outMin, glm::vec3& outMax) {
    bool any = false;
    // ВМЕСТЕ С ПОТОМКАМИ: модель, поставленная иерархией, — это пустой корень
    // и части под ним. По одному корню «показать выделенное» подводило камеру
    // вплотную к его точке, и в кадр попадал кусок ноги.
    for (int id : m_selection.All()) {
        GameObject o = m_scene->Get(id);
        if (!o.Valid()) continue;
        std::vector<entt::entity> stack{o.Entity()};
        while (!stack.empty()) {
            const entt::entity e = stack.back();
            stack.pop_back();
            glm::vec3 lo, hi;
            if (EntityWorldBounds(*m_scene, e, lo, hi)) {
                outMin = any ? glm::min(outMin, lo) : lo;
                outMax = any ? glm::max(outMax, hi) : hi;
                any = true;
            }
            for (entt::entity child : m_scene->ChildrenOf(e)) stack.push_back(child);
        }
    }
    return any;
}

void EditorLayer::FocusSelected() {
    glm::vec3 lo, hi;
    glm::vec3 target;
    float radius = 1.0f;
    if (SelectionBounds(lo, hi)) {
        target = (lo + hi) * 0.5f;
        radius = std::max(glm::length(hi - lo) * 0.5f, 0.1f);
    } else {
        // Выделено что-то без геометрии (свет, камера, пустышка) — подводим
        // камеру к его позиции: маркер всё равно нарисован, и добраться до него
        // человек хочет ровно так же.
        GameObject o = SelectedObject();
        if (!o.Valid()) return;
        target = glm::vec3(m_scene->WorldMatrix(o.Entity())[3]);
    }

    // Расстояние — из вертикального угла обзора, чтобы объект занял кадр
    // примерно на 70%: впритык он упирался бы в края, а «с запасом» съедало бы
    // смысл операции.
    const float fov = glm::radians(std::max(m_camera.Fov, 10.0f));
    const float dist = std::max(radius / std::tan(fov * 0.5f) / 0.7f, radius + 0.5f);
    m_camera.Position = target - m_camera.Front * dist;
}

void EditorLayer::DropSelectedToSurface() {
    if (m_selection.Empty()) return;
    PushUndoSnapshot();

    int moved = 0;
    for (int id : m_selection.All()) {
        GameObject o = m_scene->Get(id);
        if (!o.Valid()) continue;
        glm::vec3 lo, hi;
        if (!EntityWorldBounds(*m_scene, o.Entity(), lo, hi)) continue;

        // Луч вниз из центра НИЖНЕЙ грани: из центра объекта он сначала прошёл
        // бы сквозь него самого, а из угла — промахнулся бы мимо опоры.
        const glm::vec3 bottom((lo.x + hi.x) * 0.5f, lo.y, (lo.z + hi.z) * 0.5f);
        const glm::vec3 ro = bottom + glm::vec3(0.0f, 0.001f, 0.0f);
        const glm::vec3 rd(0.0f, -1.0f, 0.0f);

        float bestT = 1e30f;
        bool found = false;
        auto view = m_scene->Registry().view<IdComponent, MeshRendererComponent>();
        for (auto e : view) {
            // Себя и других выделенных пропускаем: они едут вместе с этим, и
            // опираться на них значило бы ставить объект сам на себя.
            if (m_selection.Contains(view.get<IdComponent>(e).Id)) continue;
            Mesh* mesh = view.get<MeshRendererComponent>(e).MeshPtr.get();
            if (!mesh) continue;
            const glm::mat4 inv = glm::inverse(m_scene->WorldMatrix(e));
            const glm::vec3 lro = glm::vec3(inv * glm::vec4(ro, 1.0f));
            const glm::vec3 lrd = glm::vec3(inv * glm::vec4(rd, 0.0f));
            sage::render::RayHit hit = sage::render::RayMesh(*mesh, lro, lrd);
            if (hit.Hit && hit.Distance < bestT) {
                bestT = hit.Distance;
                found = true;
            }
        }
        if (!found) continue;

        // Двигаем на дельту в МИРЕ, а потом переводим в локальные координаты:
        // у сущности с родителем прибавление к Transform.Position означало бы
        // смещение в системе родителя, то есть не туда.
        const float dropBy = bestT;
        Transform& tr = o.GetTransform();
        const entt::entity parent = m_scene->ParentOf(o.Entity());
        if (parent == entt::null) {
            tr.Position.y -= dropBy;
        } else {
            glm::mat4 world = m_scene->WorldMatrix(o.Entity());
            world[3].y -= dropBy;
            const glm::mat4 local = glm::inverse(m_scene->WorldMatrix(parent)) * world;
            tr.Position = glm::vec3(local[3]);
        }
        ++moved;
    }
    SetStatusMessage(moved ? (T("Dropped onto the surface: ") + std::to_string(moved))
                           : T("There is no surface under the selection"));
}

void EditorLayer::AlignSelection(int axis) {
    if (m_selection.All().size() < 2 || axis < 0 || axis > 2) return;
    GameObject primary = SelectedObject();
    if (!primary.Valid()) return;
    PushUndoSnapshot();

    // Эталон — первичная сущность (та, вокруг которой стоит гизмо): выравнивать
    // «по среднему» бессмысленно, человек всегда равняет ПО ЧЕМУ-ТО.
    const float target = m_scene->WorldMatrix(primary.Entity())[3][axis];
    for (int id : m_selection.All()) {
        if (id == primary.Id()) continue;
        GameObject o = m_scene->Get(id);
        if (!o.Valid()) continue;
        glm::mat4 world = m_scene->WorldMatrix(o.Entity());
        world[3][axis] = target;
        const entt::entity parent = m_scene->ParentOf(o.Entity());
        const glm::mat4 local =
            (parent == entt::null) ? world : glm::inverse(m_scene->WorldMatrix(parent)) * world;
        o.GetTransform().Position = glm::vec3(local[3]);
    }
    SetStatusMessage(std::string(T("Aligned along axis ")) + "XYZ"[axis]);
}

bool EditorLayer::HasPrimaryCamera() {
    auto view = m_scene->Registry().view<CameraComponent, Transform>();
    for (auto e : view) {
        if (view.get<CameraComponent>(e).Primary) return true;
    }
    return false;
}
