#pragma once
#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <stdexcept>
#include <vector>
#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include "sage/scene/Transform.h"
#include "sage/scene/WorldMatrices.h"
#include "sage/scene/Light.h"
#include "sage/ui/UIInteraction.h"
#include "sage/scene/Components.h"
#include "sage/render/Reflection.h"
#include "sage/events/Events.h"
#include "sage/anim/Tween.h"

// ---------------------------------------------------------------------------
// Scene — сцена на базе ECS (entt). Сущности (entity) — это просто id; их
// поведение/данные задаются НАВЕШАННЫМИ компонентами (см. Components.h), а
// логика — системами (см. sage/ecs/*). Это и есть «настоящая» ECS: движок не
// зашивает толстый объект с фиксированным набором полей — состав сущности
// собирается из компонентов, поэтому игры расширяют мир своими компонентами,
// не трогая ядро.
//
// GameObject ниже — тонкий ДЕСКРИПТОР (handle) поверх entt: пара {registry,
// entity} с удобными аксессорами к компонентам. Он специально копируемый и
// дешёвый — им можно свободно владеть из C++ и из Lua, он не «владеет» самой
// сущностью. Прежний код (скрипты, сериализатор) работает с тем же
// Id/Name/Transform/Color, что и раньше, — сменилась только реализация под ним.
// ---------------------------------------------------------------------------
namespace sage::gi { struct GIState; } // запечённое GI сцены (см. sage/gi/GI.h)


// Метка жизни сцены. Лежит в контексте реестра сцены (ctx) и держит слабую
// ссылку на «сцена жива». Дескриптор GameObject хранит СЫРОЙ указатель на
// реестр, и после уничтожения сцены Valid() звал бы valid() у освобождённой
// памяти — неопределённое поведение, которое «работает», пока память не
// переиспользована. Слабая ссылка гаснет раньше, чем реестр разрушается, и
// Valid() отвечает false, не трогая реестр.
struct SceneLifetime {
    std::weak_ptr<const void> Alive;
};

class GameObject {
public:
    GameObject() = default;
    // Метку жизни дескриптор берёт сам из контекста реестра: так защищены и
    // дескрипторы, собранные как GameObject(&scene.Registry(), e). У реестра
    // не от сцены (голый entt::registry в тестах) метки нет — тогда проверка
    // прежняя, и за время жизни реестра отвечает его владелец.
    GameObject(entt::registry* reg, entt::entity e) : m_reg(reg), m_entity(e) {
        if (reg) {
            if (const SceneLifetime* life = reg->ctx().find<SceneLifetime>()) {
                m_life = life->Alive;
                m_tracked = true;
            }
        }
    }

    bool Valid() const { return m_reg && (!m_tracked || !m_life.expired()) && m_reg->valid(m_entity); }
    entt::entity Entity() const { return m_entity; }
    entt::registry* Registry() const { return m_reg; }

    int Id() const { return Comp<IdComponent>().Id; }
    const std::string& Name() const { return Comp<NameComponent>().Name; }
    void SetName(const std::string& name) { Comp<NameComponent>().Name = name; }

    Transform& GetTransform() { return Comp<Transform>(); }
    const Transform& GetTransform() const { return Comp<Transform>(); }

    MeshRendererComponent& Renderer() { return Comp<MeshRendererComponent>(); }
    const MeshRendererComponent& Renderer() const { return Comp<MeshRendererComponent>(); }

    // Есть ли чем рисоваться. Нужен всем, кто ЧИТАЕТ вид объекта: пустой
    // объект (узел иерархии, точка привязки, держатель скрипта) компонента не
    // несёт, и Renderer() на нём бросает исключение.
    bool HasRenderer() const { return Valid() && m_reg->all_of<MeshRendererComponent>(m_entity); }

    // Компонент вида — ЗАВЕСТИ, если его нет. Для тех, кто вид ЗАДАЁТ:
    // «сделай этот объект кубом» из скрипта или из сети означает «пусть он
    // будет видимым», а не «ошибка, у него нет меша».
    MeshRendererComponent& EnsureRenderer() {
        if (!Valid()) throw std::runtime_error("GameObject: обращение к уничтоженной/невалидной сущности");
        return m_reg->get_or_emplace<MeshRendererComponent>(m_entity);
    }
    // Цвет из скрипта: компонент ЗАВОДИТСЯ по обращению. Пустой объект без
    // MeshRenderer — обычное дело (узел иерархии, точка привязки), а
    // «obj.Color = ...» на нём означает «пусть будет видимым», а не ошибку.
    //
    // СВЕЧЕНИЯ И ПРОЗРАЧНОСТИ У ОБЪЕКТА БОЛЬШЕ НЕТ: и то и другое — свойство
    // ПОВЕРХНОСТИ, то есть материала (см. MeshRendererComponent). Второй их
    // копии на экземпляре не бывает: две лампы с одним материалом обязаны
    // светиться одинаково, а «затухание одного объекта» делается своим
    // материалом, а не поправкой поверх общего.
    glm::vec3& ColorRef() { return m_reg->get_or_emplace<MeshRendererComponent>(m_entity).Color; }

private:
    template <typename T>
    T& Comp() const {
        if (!Valid()) throw std::runtime_error("GameObject: обращение к уничтоженной/невалидной сущности");
        // ПРОВЕРКА, А НЕ get<>(). С тех пор как пустой объект стал ДЕЙСТВИТЕЛЬНО
        // пустым (без MeshRenderer), обращение к отсутствующему компоненту
        // перестало быть невозможным случаем: его даёт любая забытая проверка в
        // панели. entt на это отвечает неопределённым поведением — чтением по
        // чужому адресу, — то есть падением где угодно, только не здесь.
        // Исключение с внятным текстом падает в том месте, где ошиблись.
        T* c = m_reg->try_get<T>(m_entity);
        if (!c) throw std::runtime_error("GameObject: у сущности нет запрошенного компонента");
        return *c;
    }

    entt::registry* m_reg = nullptr;
    entt::entity m_entity = entt::null;
    std::weak_ptr<const void> m_life;
    bool m_tracked = false;
};

class Scene {
public:
    explicit Scene(std::string name = "Untitled") : m_name(std::move(name)) {
        m_registry.ctx().emplace<SceneLifetime>(SceneLifetime{m_alive});
        TrackHierarchyComponent<IdComponent>();
        TrackHierarchyComponent<NameComponent>();
        TrackHierarchyComponent<HierarchyComponent>();
        TrackHierarchyComponent<sage::ui::InterfaceComponent>();
        TrackHierarchyComponent<sage::ui::Element>();
    }

    // Дескрипторы GameObject хранят СЫРОЙ указатель на m_registry — поэтому
    // саму сцену нельзя перемещать/копировать (адрес registry должен быть
    // стабилен). Сцены живут либо как поле по значению (GameState.SceneData),
    // либо в unique_ptr (SceneManager) — и то и другое даёт стабильный адрес.
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    Scene(Scene&&) = delete;
    Scene& operator=(Scene&&) = delete;

    const std::string& Name() const { return m_name; }
    void SetName(const std::string& name) { m_name = name; }

    entt::registry& Registry() { return m_registry; }
    const entt::registry& Registry() const { return m_registry; }

    // Версия структуры для кэшей дерева. Прямые правки HierarchyComponent
    // через Registry должны завершаться patch<HierarchyComponent>(), чтобы
    // читатели увидели смену родителя/порядка. SetParent/MoveObjects делают это сами.
    uint64_t HierarchyRevision() const { return m_hierarchyRevision; }

    // Создаёт сущность с базовым набором компонентов (Id/Name/Transform/
    // MeshRenderer) и авто-присвоенным последовательным id.
    GameObject CreateObject(const std::string& name) {
        return CreateObjectWithId(name, m_nextId++);
    }

    // То же, но с явным id — используется сериализатором при загрузке сцены,
    // чтобы сохранить id из файла. Обычный код зовёт CreateObject.
    // Занятый id (битый/правленный руками файл сцены с дубликатами) молча
    // перезаписал бы карту id->entity — прежняя сущность стала бы недостижимой
    // (утечка в registry, RemoveObject её больше не найдёт). Вместо этого
    // выдаём ближайший свободный id; фактический id — в возвращённом объекте.
    GameObject CreateObjectWithId(const std::string& name, int id) {
        GameObject obj = CreateEmptyObjectWithId(name, id);
        m_registry.emplace<MeshRendererComponent>(obj.Entity());
        return obj;
    }

    // ДЕЙСТВИТЕЛЬНО пустой объект: только Id, Name и Transform.
    //
    // ЗАЧЕМ ОТДЕЛЬНО. «Создать пустой объект» в редакторе давал объект с
    // MeshRenderer — то есть уже не пустой: в инспекторе висела секция «Меш» с
    // цветом, тенями и слотом материала, а в списке компонентов «Меш» стоял
    // добавленным. Пустой объект берут ровно для обратного — как узел иерархии,
    // точку привязки, держатель скрипта, — и первым делом этот компонент
    // приходилось снимать вручную, догадавшись, что он лишний.
    GameObject CreateEmptyObject(const std::string& name) {
        return CreateEmptyObjectWithId(name, m_nextId++);
    }

    // ПАПКА СПИСКА (см. FolderComponent): пустой объект с меткой. Transform у
    // неё есть — его ждут скрипты, физика и интерфейс у ЛЮБОЙ сущности, — но в
    // мировую матрицу потомков он не входит (см. WorldMatrix ниже).
    GameObject CreateFolder(const std::string& name) {
        GameObject obj = CreateEmptyObject(name);
        m_registry.emplace<FolderComponent>(obj.Entity());
        return obj;
    }

    // Выключен ли объект — С УЧЁТОМ РОДИТЕЛЕЙ. Проверка идёт вверх по цепочке:
    // выключенная папка обязана погасить всё, что в ней лежит, на любой глубине.
    // Число сущностей ограничивает обход только при повреждённой циклической
    // связи; в корректном дереве цепочка не может быть длиннее этого числа.
    bool IsHidden(entt::entity e) const {
        size_t remaining = m_registry.storage<entt::entity>()->size();
        for (; remaining > 0 && e != entt::null && m_registry.valid(e); --remaining) {
            if (m_registry.all_of<HiddenComponent>(e)) return true;
            const auto* h = m_registry.try_get<HierarchyComponent>(e);
            if (!h) return false;
            e = h->Parent;
        }
        return false;
    }

    bool IsFolder(entt::entity e) const {
        return e != entt::null && m_registry.valid(e) && m_registry.all_of<FolderComponent>(e);
    }

    GameObject CreateEmptyObjectWithId(const std::string& name, int id) {
        while (m_idToEntity.find(id) != m_idToEntity.end()) id = m_nextId++;
        entt::entity e = m_registry.create();
        m_registry.emplace<IdComponent>(e, IdComponent{id});
        m_registry.emplace<NameComponent>(e, NameComponent{name});
        m_registry.emplace<Transform>(e);
        m_idToEntity[id] = e;
        return GameObject(&m_registry, e);
    }

    // Удаляет сущность ВМЕСТЕ с её поддеревом (детьми, внуками, …) и отвязывает
    // её от родителя. Так удаление узла иерархии в редакторе убирает всю ветку.
    void RemoveObject(int id) {
        auto it = m_idToEntity.find(id);
        if (it == m_idToEntity.end()) return;
        entt::entity e = it->second;
        DetachFromParent(e);
        DestroySubtree(e);
    }

    // --- Иерархия (родитель/дети) ------------------------------------------
    // Делает parent родителем child (parent == entt::null — открепить в корень).
    // Двусторонняя связь; циклы предотвращаются (нельзя сделать родителем своего
    // потомка). Мировая матрица ребёнка = WorldMatrix(parent) * его локальная.
    void SetParent(entt::entity child, entt::entity parent) {
        if (child == entt::null || !m_registry.valid(child) || child == parent) return;
        if (parent != entt::null && (!m_registry.valid(parent) || IsDescendant(parent, child))) return;

        auto& hc = m_registry.get_or_emplace<HierarchyComponent>(child);
        if (hc.Parent != entt::null && m_registry.valid(hc.Parent)) {
            if (auto* oldp = m_registry.try_get<HierarchyComponent>(hc.Parent)) {
                auto& v = oldp->Children;
                v.erase(std::remove(v.begin(), v.end(), child), v.end());
            }
        }
        hc.Parent = parent;
        if (parent != entt::null) {
            auto& ph = m_registry.get_or_emplace<HierarchyComponent>(parent);
            if (std::find(ph.Children.begin(), ph.Children.end(), child) == ph.Children.end())
                ph.Children.push_back(child);
        }
        m_registry.patch<HierarchyComponent>(child);
    }
    void SetParentById(int childId, int parentId) {
        entt::entity c = Resolve(childId), p = Resolve(parentId);
        SetParent(c, p);
    }
    entt::entity ParentOf(entt::entity e) const {
        const auto* h = m_registry.try_get<HierarchyComponent>(e);
        return (h && m_registry.valid(h->Parent)) ? h->Parent : entt::null;
    }
    // Родитель, КАКИМ ЕГО ВИДИТ ИГРА: ближайший предок, который не папка.
    // Папка — порядок в списке редактора, а не часть игры: скрипт, спросивший
    // obj.parent у фонаря, разложенного по папке «Свет», должен получить того
    // же родителя (или nil), что и до раскладки.
    entt::entity GameParentOf(entt::entity e) const {
        entt::entity p = ParentOf(e);
        for (int guard = 0; guard < 64 && p != entt::null && IsFolder(p); ++guard) p = ParentOf(p);
        return (p != entt::null && IsFolder(p)) ? entt::null : p;
    }

    // Мировая матрица: композиция локальных матриц по цепочке родителей.
    glm::mat4 WorldMatrix(entt::entity e) const {
        if (e == entt::null || !m_registry.valid(e)) return glm::mat4(1.0f);
        const Transform* tr = m_registry.try_get<Transform>(e);
        // ПАПКА НЕ ДВИГАЕТ СОДЕРЖИМОЕ. Она заведена ради порядка в списке, и
        // если бы её Transform входил в матрицу, «сложить фонари в папку»
        // означало бы сдвинуть их все — то самое, из-за чего группировать
        // родителем и было нельзя (см. FolderComponent).
        glm::mat4 local = (tr && !m_registry.all_of<FolderComponent>(e)) ? tr->GetMatrix()
                                                                        : glm::mat4(1.0f);
        const auto* h = m_registry.try_get<HierarchyComponent>(e);
        if (h && h->Parent != entt::null && m_registry.valid(h->Parent))
            return WorldMatrix(h->Parent) * local;
        return local;
    }
    glm::mat4 WorldMatrixById(int id) const {
        auto it = m_idToEntity.find(id);
        return it == m_idToEntity.end() ? glm::mat4(1.0f) : WorldMatrix(it->second);
    }

    // Мировые матрицы ВСЕХ сущностей с Transform одним мемоизированным проходом:
    // O(n) на кадр вместо O(n·глубина) при повызовном WorldMatrix на каждую
    // сущность (рендер зовёт матрицу для каждой видимой сущности в КАЖДОМ
    // проходе — тени/вьюпорт/игра; общие родительские цепочки пересчитывались
    // многократно). out переиспользуется вызывающим между кадрами — ёмкость
    // хэш-таблицы не переаллоцируется.
    void ComputeWorldMatrices(sage::WorldMatrices& out) const {
        out.Clear();
        auto view = m_registry.view<Transform>();
        // Быстрый путь для сцен БЕЗ иерархии — а это подавляющее большинство
        // сущностей в любой сцене. У них мировая матрица равна локальной, и
        // рекурсия с проверкой родителя стоит дороже самой матрицы.
        auto hier = m_registry.view<HierarchyComponent>();
        if (hier.empty()) {
            for (auto e : view) out.Set(e, view.get<Transform>(e).GetMatrix());
            return;
        }
        for (auto e : view) WorldMatrixMemo(e, out);
    }

    GameObject FindByName(const std::string& name) {
        auto view = m_registry.view<NameComponent>();
        for (auto e : view) {
            if (view.get<NameComponent>(e).Name == name) return GameObject(&m_registry, e);
        }
        return GameObject(&m_registry, entt::null);
    }

    GameObject Get(int id) {
        auto it = m_idToEntity.find(id);
        if (it == m_idToEntity.end()) return GameObject(&m_registry, entt::null);
        return GameObject(&m_registry, it->second);
    }

    size_t Count() const { return m_idToEntity.size(); }

    // Объекты верхнего уровня (без родителя) — в том порядке, в каком их видит
    // человек и пишет файл: по месту среди братьев, затем по номеру. Порядок
    // обхода entt для этого не годится: он зависит от истории создания и
    // удаления.
    std::vector<entt::entity> Roots() const {
        std::vector<entt::entity> out;
        for (const auto& [id, e] : m_idToEntity) {
            if (!m_registry.valid(e)) continue;
            const auto* h = m_registry.try_get<HierarchyComponent>(e);
            if (h && h->Parent != entt::null && m_registry.valid(h->Parent)) continue;
            out.push_back(e);
        }
        SortSiblings(out);
        return out;
    }

    // Место объекта среди братьев (см. HierarchyComponent::Order).
    int SiblingOrder(entt::entity e) const {
        const auto* h = m_registry.try_get<HierarchyComponent>(e);
        return h ? h->Order : 0;
    }

    // Дети в порядке списка; parent == entt::null — корни сцены.
    std::vector<entt::entity> ChildrenOf(entt::entity parent) const {
        if (parent == entt::null) return Roots();
        std::vector<entt::entity> out;
        if (const auto* h = m_registry.try_get<HierarchyComponent>(parent))
            for (entt::entity c : h->Children)
                if (m_registry.valid(c)) out.push_back(c);
        SortSiblings(out);
        return out;
    }

    // ПЕРЕНОС ГРУППЫ ОБЪЕКТОВ НА МЕСТО — то, что делает перетаскивание в
    // списке сцены. ids — в том порядке, в каком они должны встать (порядок
    // строк на экране, а не порядок щелчков): группа «лампа, стол, стул»
    // приезжает именно так, а не вперемешку.
    //
    // parentId — новый родитель (-1 — корень). anchorId — сосед, рядом с
    // которым встать (-1 — в конец), after — после него, иначе перед.
    //
    // Объект, чей предок тоже в группе, едет вместе с предком и сам не
    // переставляется: иначе перетаскивание папки с выделенным содержимым
    // вытряхивало бы содержимое из папки. Нельзя положить объект в самого
    // себя или в своего потомка — такие пропускаются, остальные едут.
    // Возвращает, сколько объектов переехало.
    int MoveObjects(const std::vector<int>& ids, int parentId, int anchorId = -1, bool after = false) {
        const entt::entity parent = parentId < 0 ? entt::null : Resolve(parentId);
        if (parentId >= 0 && parent == entt::null) return 0;
        std::vector<entt::entity> group;
        for (int id : ids) {
            const entt::entity e = Resolve(id);
            if (e == entt::null || std::find(group.begin(), group.end(), e) != group.end()) continue;
            if (parent != entt::null && (e == parent || IsDescendant(parent, e))) continue;
            group.push_back(e);
        }
        // Едет вместе с предком — сам не переставляется.
        std::vector<entt::entity> top;
        for (entt::entity e : group) {
            bool carried = false;
            for (entt::entity other : group)
                if (other != e && IsDescendant(e, other)) carried = true;
            if (!carried) top.push_back(e);
        }
        if (top.empty()) return 0;

        // Братья на новом месте без переезжающих, затем группа на своё место.
        std::vector<entt::entity> siblings = ChildrenOf(parent);
        siblings.erase(std::remove_if(siblings.begin(), siblings.end(),
                                      [&](entt::entity s) {
                                          return std::find(top.begin(), top.end(), s) != top.end();
                                      }),
                       siblings.end());
        size_t at = siblings.size();
        const entt::entity anchor = anchorId < 0 ? entt::null : Resolve(anchorId);
        if (anchor != entt::null) {
            const auto it = std::find(siblings.begin(), siblings.end(), anchor);
            if (it != siblings.end()) at = (size_t)(it - siblings.begin()) + (after ? 1 : 0);
        }
        siblings.insert(siblings.begin() + (std::ptrdiff_t)at, top.begin(), top.end());

        for (entt::entity e : top) SetParent(e, parent);
        // Порядок родителя — тоже по списку: Children хранит его в том же
        // виде, в каком его обходят системы (UI, скрипты).
        for (size_t i = 0; i < siblings.size(); ++i)
            m_registry.get_or_emplace<HierarchyComponent>(siblings[i]).Order = (int)i;
        if (parent != entt::null)
            m_registry.get_or_emplace<HierarchyComponent>(parent).Children = siblings;
        return (int)top.size();
    }

    int NextId() const { return m_nextId; }
    void SetNextId(int id) { m_nextId = id; }

    // ШИНА СОБЫТИЙ СЦЕНЫ. Принадлежит именно сцене, а не движку целиком: при
    // загрузке следующего уровня подписки предыдущего обязаны исчезнуть вместе
    // с ним. Глобальная шина держала бы обработчики выгруженного уровня — и
    // событие «игрок вошёл в зону» звало бы код мёртвой сцены.
    //
    // Через неё разговаривают все: кнопка интерфейса, скрипт на Lua и код на
    // C++ (см. sage/events/Events.h).
    sage::events::Bus Events;

    // ТВИНЫ СЦЕНЫ — единственный проигрыватель: и твины из Lua (Tween.to), и
    // собранные в редакторе (TweenComponent), и кнопка Play окна Tween идут
    // здесь. Принадлежит сцене по той же причине, что и шина: твины уровня
    // уходят вместе с ним (см. sage/anim/Tween.h).
    sage::anim::TweenPlayer Tweens;

    // Освещение — часть сцены наравне с сущностями (сохраняется/загружается
    // вместе с ней). Пока это единый environment, а не per-entity компонент —
    // так проще и совпадает с прежним поведением.
    LightingEnvironment Lighting;

    // Отражения — тоже свойство сцены, а не рендера: в открытом море отражается
    // небо, в помещении — снятый зондом куб, а высота воды принадлежит игре.
    sage::render::ReflectionSettings Reflections;

    // Что интерфейс сцены увидел от мыши в этом кадре (курсор, нажатие,
    // отпускание). Живёт в сцене, а не в хозяине кадра, потому что читает это
    // ИГРА через sage.ui.*, а хозяев кадра двое — плеер и панель Game
    // редактора: держать состояние у каждого значило бы, что в редакторе
    // перетаскивание предметов работает иначе, чем в игре, или не работает.
    sage::ui::UIInputResult UiFrame;

    // Запечённое глобальное освещение (лайтмапы + GI-объём проб, см. sage/gi).
    // nullptr — GI не запекалось. shared_ptr намеренно: снапшоты сцены
    // редактора (undo/Play) переносят бейк без повторного запекания
    // (sage::gi::Transplant), а рендер безопасно держит ссылку на кадр.
    std::shared_ptr<sage::gi::GIState> GI;

    // Слои сцены (sage/scene/SceneLayer.h): заведённые списком, в порядке
    // показа. Назначение объекта — SceneLayerComponent.
    std::vector<std::string> Layers;

private:
    void HierarchyChanged(entt::registry&, entt::entity) { ++m_hierarchyRevision; }

    template <typename T>
    void TrackHierarchyComponent() {
        m_registry.on_construct<T>().template connect<&Scene::HierarchyChanged>(*this);
        m_registry.on_destroy<T>().template connect<&Scene::HierarchyChanged>(*this);
        m_registry.on_update<T>().template connect<&Scene::HierarchyChanged>(*this);
    }

    entt::entity Resolve(int id) const {
        auto it = m_idToEntity.find(id);
        return it == m_idToEntity.end() ? entt::null : it->second;
    }

    // Рекурсия WorldMatrix с мемо-таблицей: каждая сущность (и каждый общий
    // родитель) считается ровно один раз за проход ComputeWorldMatrices.
    glm::mat4 WorldMatrixMemo(entt::entity e, sage::WorldMatrices& memo) const {
        if (const glm::mat4* done = memo.Find(e)) return *done;
        const Transform* tr = m_registry.try_get<Transform>(e);
        // Папка не двигает содержимое и здесь — как в WorldMatrix. Этот путь
        // рисует кадр, WorldMatrix — физика и гизмо: расходились они только у
        // папок, и сдвинутая папка уносила картинку вложенных объектов, а
        // коллайдеры оставляла на месте.
        glm::mat4 world = (tr && !m_registry.all_of<FolderComponent>(e)) ? tr->GetMatrix() : glm::mat4(1.0f);
        const auto* h = m_registry.try_get<HierarchyComponent>(e);
        if (h && h->Parent != entt::null && m_registry.valid(h->Parent))
            world = WorldMatrixMemo(h->Parent, memo) * world;
        memo.Set(e, world);
        return world;
    }
    // Является ли node потомком ancestor (поднимаясь по родителям node, встретим ancestor).
    bool IsDescendant(entt::entity node, entt::entity ancestor) const {
        while (node != entt::null && m_registry.valid(node)) {
            const auto* h = m_registry.try_get<HierarchyComponent>(node);
            if (!h) return false;
            if (h->Parent == ancestor) return true;
            node = h->Parent;
        }
        return false;
    }
    // По месту среди братьев, при равенстве — по номеру (старые сцены).
    void SortSiblings(std::vector<entt::entity>& list) const {
        std::stable_sort(list.begin(), list.end(), [this](entt::entity a, entt::entity b) {
            const int oa = SiblingOrder(a), ob = SiblingOrder(b);
            if (oa != ob) return oa < ob;
            const auto* ia = m_registry.try_get<IdComponent>(a);
            const auto* ib = m_registry.try_get<IdComponent>(b);
            return (ia ? ia->Id : 0) < (ib ? ib->Id : 0);
        });
    }
    void DetachFromParent(entt::entity e) {
        auto* h = m_registry.try_get<HierarchyComponent>(e);
        if (h && h->Parent != entt::null && m_registry.valid(h->Parent)) {
            if (auto* p = m_registry.try_get<HierarchyComponent>(h->Parent)) {
                auto& v = p->Children;
                v.erase(std::remove(v.begin(), v.end(), e), v.end());
            }
        }
    }
    // Рекурсивно уничтожает сущность и всё её поддерево (с чисткой карты id).
    void DestroySubtree(entt::entity e) {
        if (!m_registry.valid(e)) return;
        std::vector<entt::entity> kids;
        if (auto* h = m_registry.try_get<HierarchyComponent>(e)) kids = h->Children;
        for (auto k : kids) DestroySubtree(k);
        if (auto* idc = m_registry.try_get<IdComponent>(e)) {
            m_idToEntity.erase(idc->Id);
            // Сигналы уничтоженного объекта больше некому слать, а их
            // обработчики держат замыкания (функции скриптов, ссылки на
            // другие объекты) — снимаем сразу, а не «когда-нибудь».
            Events.DisconnectObject(idc->Id);
        }
        if (m_registry.valid(e)) m_registry.destroy(e);
    }

    std::string m_name;
    uint64_t m_hierarchyRevision = 0;
    entt::registry m_registry;
    std::unordered_map<int, entt::entity> m_idToEntity;
    int m_nextId = 1;
    // Объявлена ПОСЛЕ реестра — значит, разрушается раньше него: дескрипторы
    // видят «сцены нет» до того, как память реестра освобождена.
    std::shared_ptr<const bool> m_alive = std::make_shared<const bool>(true);
};
