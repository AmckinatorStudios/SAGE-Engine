#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "AssetPreview.h"
#include "sage/audio/AudioEngine.h"
#include "sage/audio/AudioScrub.h"
#include "FileBrowser.h"


class EditorHost;
class GameObject;
class Texture;
class Material;
struct MeshRendererComponent;
enum class UIAnchor;

// Панель Inspector — свойства выбранной сущности (имя/Transform/MeshRenderer/
// Material/компоненты с Add/Remove) и редактор выбранного в Assets файла
// (.sagemat правится живьём в разделяемом экземпляре, Save пишет на диск).
//
// Это ДВА РАЗНЫХ ПРЕДМЕТА ПРАВКИ, и панель держит их в разных вкладках. Раньше
// они шли одной простынёй, разделённые чертой: сверху материал из Assets, снизу
// свойства сущности. Читалось как один список свойств одного объекта — при том
// что область действия у них разная (файл материала общий для всех, кто им
// покрашен, а Transform принадлежит одной сущности), и человек не понимал, что
// именно он сейчас меняет.
// Какие компоненты человек снял крестиком в шапке секции за этот кадр. Снимаются
// они ПОСЛЕ всех секций: снять компонент посреди отрисовки значило бы, что
// следующая секция читает уже удалённое.
struct EntityRemovals {
    bool Mesh = false;
    bool Camera = false;
    bool Light = false;
    bool PostProcess = false;
    bool ObjectEffects = false;
    bool Interface = false;
    bool GiStatic = false;
    bool Net = false;
    bool Script = false;
    bool Body = false;
    bool Collider = false;
    bool Character = false;
    bool Joint = false;
    bool Animation = false;
    bool PropertyAnim = false;
    bool Tween = false;
    bool Probe = false;
    bool Ik = false;
    bool Emitter = false;
    bool Audio = false;
    bool Ai = false;
    bool VisualScript = false;
    bool RenderTexture = false;
};

namespace sage::editor {
// Раздел Geometry процедурного примитива (InspectorPanel_Geometry.cpp): у
// модели и пустого объекта его нет.
void DrawPrimitiveGeometry(EditorHost& host, MeshRendererComponent& mr);
void DrawTerrainBrushControls(EditorHost&, MeshRendererComponent&);
void DrawTerrainProperties(EditorHost& host, MeshRendererComponent& mr);
} // namespace sage::editor

// Секция Render Texture (InspectorPanel_RenderTexture.cpp).
void DrawRenderTextureSection(EditorHost& host, GameObject obj, entt::registry& reg, bool* remove);

class InspectorPanel {
public:
    void Draw(EditorHost& host, bool* open, const std::string& windowId = "Inspector");

    // Освободить GPU-ресурсы превью, пока контекст жив (см. AssetPreview).
    void Shutdown() { m_preview.Shutdown(); }

    // СОСТАВ МЕНЮ «ДОБАВИТЬ КОМПОНЕНТ»: категория -> имена компонентов, в том
    // же порядке, в каком меню их рисует.
    //
    // Публично — потому что это ДОГОВОР, а не подробность рисования. Меню
    // сворачивается по категориям, и свойство «записи одной категории идут
    // подряд» перестало быть косметикой: запись, вставленная не в свою группу,
    // открыла бы категорию вторым заголовком. Проверить это глазами нельзя —
    // выглядит как две одинаковые строки в списке из полутора десятков.
    static std::vector<std::pair<std::string, std::vector<std::string>>> AddComponentMenuContents();
    // Встроенные компоненты реестра, которых нет ни в меню, ни в списке
    // «намеренно не в меню» (kNotInMenu). Должно быть пусто: иначе компонент
    // существует, а добавить его из редактора нельзя.
    static std::vector<std::string> ComponentsMissingFromMenu();

    // Смена проекта: отпустить обложки прошлого. Ключ обложки — путь ассета,
    // а он в каждом проекте свой и ведёт к другому файлу.
    void ForgetProject() { m_preview.ForgetProject(); }

private:
public:
    // Связанные оси масштаба: что получится, если из before потянули одну ось
    // и получили after. Открыто ради проверки без интерфейса.
    static glm::vec3 LinkScaleAxes(const glm::vec3& before, const glm::vec3& after);

private:
    // Замок связи осей масштаба (см. Transform в InspectorPanel_Entity.cpp).
    bool m_uniformScale = true;
    bool m_uniformScaleLoaded = false;

    // Что за файл выбран в Assets — по нему выбирается редактор.
    enum class AssetKind { None, Material, Prefab, Model, Audio, Other };
    // ЧТО ПАНЕЛЬ ПОКАЗЫВАЕТ СЕЙЧАС: объект сцены или файл из Assets. Не
    // вкладка — предмет правки: он всегда ОДИН и следует за последним выбором.
    enum class Focus { Object, Asset };

    static AssetKind ClassifyAsset(const std::filesystem::path& path);
    // Заголовок раздела: значок, имя, вид предмета правки — и замок панели в
    // той же строке (см. .cpp: почему именно здесь, а не перед заголовком).
    void DrawSectionHeader(EditorHost& host, const char* icon, const char* kind,
                           const std::string& name, const std::string& subtitle);
    // Замок панели, прижатый к правому краю ТЕКУЩЕЙ строки.
    void DrawLockButton(EditorHost& host);
    void DrawObjectSection(EditorHost& host);
    // Шапка объекта: значок и тип, имя, замок, тег, слой сцены, «переходит
    // в следующую сцену» (InspectorPanel_Object.cpp).
    void DrawObjectIdentity(EditorHost& host, GameObject obj);
    void DrawSceneLayersPopup(EditorHost& host);
    void DrawAssetSection(EditorHost& host, AssetKind kind);

    Focus m_focus = Focus::Object;
    // Выбор прошлого кадра: событий выбора панель не получает, и «что выбрали
    // последним» вычисляется сравнением состояния.
    int m_lastEntityId = -1;
    std::string m_lastAssetPath;

    void DrawMaterialEditor(EditorHost& host);
    // Поля материала — общие для редактора ассета и для блока «Править
    // материал» в секции Mesh объекта. preview — 3D-шарик (в инспекторе
    // объекта его заменяет обложка слота, второй шарик там лишний).
    void DrawMaterialFields(EditorHost& host, const std::shared_ptr<Material>& material,
                            const std::string& path, bool preview);
    // Какие материалы раскрыты для правки прямо в секции Mesh (по пути).
    std::string m_inlineMaterial;
    // Форма и сглаживание крупного превью материала (индекс в списке форм:
    // шар, куб, плоскость, цилиндр, конус, капсула). Живут в панели, а не в
    // материале: это способ СМОТРЕТЬ, и переключение материалов их не сбрасывает.
    int m_materialShape = 0;
    bool m_materialFlat = false;
    bool m_materialLabelsFit = true;   // подписи полей материала видны целиком (самопроверка)
public:
    bool MaterialLabelsFit() const { return m_materialLabelsFit; }
    void ForgetMaterialLabelsFit() { m_materialLabelsFit = false; }   // до следующей отрисовки полей
private:
    // --- ПРОИГРЫВАТЕЛЬ ЗВУКОВОГО ФАЙЛА --------------------------------------
    //
    // Выбрал .wav в Assets — слышишь его. До этого послушать файл можно было
    // ровно одним способом: повесить его на объект компонентом Audio и нажать
    // «Послушать» там, то есть насорить в сцене ради проверки, тот ли это
    // выстрел. Проигрыватель отвечает на вопрос «что это за файл» на месте.
    //
    // Волна рисуется движковым декодером (AudioEngine::DecodeToMono) — тем же,
    // что и проигрывает: иначе нашёлся бы формат, который слышно, но не видно.
    void DrawAudioPlayer(EditorHost& host);
    void StopAudioPreview(EditorHost& host);

    // Что сейчас в проигрывателе. Путь — чтобы заметить смену файла и снять
    // прежний звук: иначе выбор второго файла играл бы поверх первого.
    std::string m_audioPath;
    AudioEngine::SoundHandle m_audioHandle = 0;
    bool m_audioLoop = false;
    // Бегунок: пока тянут, звук на паузе; перемотка — одна, при отпускании.
    sage::audio::ScrubState m_audioScrub;
    // Откуда начать, если бегунок сдвинули у остановленного звука.
    float m_audioStartAt = 0.0f;
    float m_audioVolume = 1.0f;
    // Огибающая для рисования: пары «минимум-максимум» по столбцам. Считается
    // один раз на файл — декодирование минуты звука это миллионы сэмплов, и
    // делать это каждый кадр значило бы уронить редактор на первом же выборе.
    std::vector<std::pair<float, float>> m_audioWave;
    float m_audioSeconds = 0.0f;

    // Префаб: вращаемая 3D-обложка + постановка в сцену (см. AssetPreview::RenderPrefab).
    void DrawPrefabPreview(EditorHost& host);

    // Слот текстуры: превью, путь, «Обзор…», «Из Assets», «Очистить».
    //
    // Раньше на месте слота стояло голое поле ввода, применявшееся по Enter, —
    // то есть путь к текстуре надо было ЗНАТЬ и напечатать без опечатки, а
    // единственной обратной связью была строчка в консоли. Слот показывает саму
    // картинку: назначено ли что-то и то ли это, что хотели, видно сразу.
    void DrawTextureSlot(EditorHost& host, const char* label, std::string& path,
                         const std::shared_ptr<Texture>& tex, const char* tooltip,
                         Material& material);

    // Свой шейдер материала — тем же слотом и по той же причине. Пара .vert/
    // .frag выбиралась двумя полями ввода с применением по Enter: набранное без
    // Enter молча пропадало, а промах в пути был виден только в консоли.
    void DrawShaderSlot(EditorHost& host, const char* label, std::string& path,
                        const std::shared_ptr<Material>& material);

    AssetPreview m_preview;
    FileBrowser m_browser;
    // Куда положить результат обзора. Указатель на строку материала: сам
    // материал живёт в кэше ресурсов и переживает кадры, а диалог отвечает
    // через кадр.
    std::string* m_browseTarget = nullptr;
    bool m_browseIsShader = false;   // после выбора шейдера нужен ShaderPtr.reset()
    bool m_browseIsMesh = false;     // после выбора модели её надо загрузить
    bool m_browseIsMaterial = false; // после выбора материала его надо подгрузить
    bool m_browseCreateMaterial = false; // путь спрошен ради СОЗДАНИЯ файла
    // Сущность, которой достанется выбранный в диалоге скрипт. Id, а не
    // указатель на поле компонента: диалог отвечает через кадр, а сцену за это
    // время могут перезагрузить (undo, открытие другой сцены).
    int m_browseScriptEntity = -1;
    int m_browseScriptSlot = -1;     // какой из скриптов объекта (ScriptComponent::Scripts)
    // Переименование группы скриптов на месте заголовка: какая группа, у
    // какого объекта, набираемое имя и «имя не подошло».
    std::string m_scriptGroupRenaming;
    int m_scriptGroupEntity = -1;
    std::string m_scriptGroupEdit;
    bool m_scriptGroupBadName = false;
    // То же для звукового файла и по той же причине: диалог отвечает через
    // кадр, а сцену за это время могут перезагрузить.
    int m_browseAudioEntity = -1;
    // Файл эффекта частиц: загрузить в эмиттер сущности / сохранить её эффект.
    int m_browseLoadEffectEntity = -1;
    int m_browseSaveEffectEntity = -1;
    bool m_pendingMeshLoad = false;  // загрузку делаем в кадре, а не из колбэка диалога
    void DrawModelImportEditor(EditorHost& host); // настройки импорта выбранной модели

    // Mesh Renderer одной секцией, в порядке самой структуры компонента:
    // ЧТО рисуем -> ЧЕМ красим -> чем ЭТОТ экземпляр отличается от других.
    // Раньше первое и третье лежали вперемешку под заголовком «Mesh Renderer»,
    // а второе — отдельным заголовком «Material», как будто это другой
    // компонент; см. комментарий на месте вызова.
    // animated — модель этого объекта рисует скелетный проход. Тогда пустой
    // MeshPtr это НОРМА, а не «модель не загрузилась»: статическую копию
    // такому объекту не грузят намеренно (см. загрузчик сцены).
    // Сущность целиком, а не только её MeshRenderer: модель со скелетом
    // приносит с собой компонент Animation (см. ModelMaterialImport.h), и
    // поставить её, имея на руках один MeshRenderer, нельзя.
    void DrawMeshSlot(EditorHost& host, entt::entity entity, MeshRendererComponent& mr,
                      bool animated);
    void DrawMaterialSlot(EditorHost& host, MeshRendererComponent& mr);
    // Слоты материалов по ЧАСТЯМ модели (см. sage::render::Submesh). Рисуются
    // только у моделей, которые разметку несут: у куба и одноматериального
    // ассета показывать было бы нечего.
    void DrawSubmeshMaterials(EditorHost& host, MeshRendererComponent& mr);
    void DrawMaterialSlotsContent(EditorHost& host, MeshRendererComponent& mr);
    void CreateMaterialForObject(EditorHost& host, MeshRendererComponent& mr);
    void WriteMaterialForObject(EditorHost& host, MeshRendererComponent& mr,
                                const std::string& path);
    // Материал модели — вместе с моделью: .sagemat рядом с файлом модели, если
    // его ещё нет, и назначение его сущности.
    void AutoAssignModelMaterial(EditorHost& host, MeshRendererComponent& mr);
    void DrawEntityProperties(EditorHost& host);
    // Инспектор элемента интерфейса: посекционно по ЧАСТЯМ, из которых элемент
    // собран (sage::ui::Fill/Label/Image/...). Раньше здесь была одна простыня
    // на сорок полей с ветками «что показывать при этом виде элемента»; теперь
    // показывается ровно то, из чего элемент сделан, и там же это меняется.
    void DrawUIElement(EditorHost& host, GameObject obj);
    // Выбор якоря сеткой 3x3 — так же, как якорь выглядит на экране.
    bool DrawAnchorPicker(UIAnchor& anchor);
    // Серое пояснение с переносом строк (см. пояснение в .cpp).
    static void HintWrapped(const char* fmt, ...);
    // Солнце сцены: азимут/высота и диск в небе — на самом объекте (см. .cpp).
    static void DrawSunSection(EditorHost& host, GameObject obj);
    // Группы секций объекта — по файлу на группу (InspectorPanel_Physics.cpp,
    // _Animation.cpp, _Effects.cpp): DrawEntityProperties зовёт их по порядку.
    void DrawPhysicsSections(EditorHost& host, GameObject obj, entt::registry& reg, EntityRemovals& rm);
    void DrawAnimationSections(EditorHost& host, GameObject obj, entt::registry& reg, EntityRemovals& rm);
    void DrawEffectSections(EditorHost& host, GameObject obj, entt::registry& reg, EntityRemovals& rm);
    void DrawAiSection(EditorHost& host, GameObject obj, entt::registry& reg, EntityRemovals& rm);
    void DrawScriptSection(EditorHost& host, GameObject obj, entt::registry& reg, EntityRemovals& rm);
    void DrawVisualScriptSection(EditorHost& host, GameObject obj, entt::registry& reg, EntityRemovals& rm);
    void DrawAddComponentMenu(EditorHost& host, GameObject obj);
    char m_addComponentFilter[64] = ""; // поиск в списке компонентов
    bool m_addComponentFocus = false;   // поставить курсор в поиск при открытии
};
