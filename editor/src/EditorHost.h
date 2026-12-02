#pragma once
#include "EditorTypes.h"

#include "sage/ui/UISceneSystem.h"
#include "EditorHistory.h"
#include "EditorSelection.h"
#include "EditorTools.h"
#include "UIToolSettings.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "sage/scene/Scene.h"
#include "sage/render/Camera.h"
#include "sage/core/Config.h"
#include "sage/input/InputSystem.h"

class Project;
class AudioEngine;
class PhysicsScene;
class ScriptEngine;

// ---------------------------------------------------------------------------
// EditorHost — контракт операций редактора, доступных панелям.
//
// Архитектура редактора v3: каждая панель (panels/*.h) — самостоятельный
// класс, владеющий СВОИМ UI-состоянием (поиск, буферы ввода, цели модалок) и
// зависящий только от этого интерфейса. EditorLayer реализует хост и
// оркестрирует панели. Это даёт:
//   • независимую разработку/тестирование панелей (хост подменяем);
//   • у EditorLayer остаётся ядро: сцена/проект/Play/undo/рендер/диалоги;
//   • новая панель = новый файл в panels/ + вызов Draw() в кадре, без
//     врастания в god-object.
// ---------------------------------------------------------------------------
namespace sage::editor { class PanelRegistry; }

// Профиль целевой платформы сборки. Платформа однозначно определяется путём к
// SagePlayer: именно он уходит в GameBuildRequest::Player.
struct BuildTargetInfo {
    std::string Id;           // "windows-x64" | "linux-x64" | "macos-arm64"
    std::string Name;         // "Windows"
    std::string Architecture; // "x64"
    std::filesystem::path PlayerPath;
    std::string UnavailableReason;
    bool Available = false;
};

class EditorHost {
public:
    virtual ~EditorHost() = default;

    // --- сцена и выбор ---
    virtual Scene& CurrentScene() = 0;
    // СЦЕНА УРОВНЯ — и тогда, когда на месте текущей стоит документ
    // интерфейса: камеры рендер-текстур живут в уровне, а выбирают их в
    // картинке интерфейса.
    virtual Scene& LevelScene() { return CurrentScene(); }
    // ВЫБОР — ОТДЕЛЬНЫЙ ОБЪЕКТ (см. EditorSelection.h), а не семь методов здесь.
    //
    // Выбор множественный, и правила у него свои: «первичная» — последняя
    // добавленная (под неё встаёт инспектор и пивот гизмо), пустой набор
    // сбрасывает первичную, повторное добавление не удваивает. Пока это были
    // семь плоских методов контракта, правила жили в реализации хоста, и
    // проверить их можно было только запустив редактор целиком.
    //
    // Панель работает с объектом напрямую: у выбора нет побочных действий на
    // слой, ради которых стоило бы держать переходники.
    virtual EditorSelection& Selection() = 0;
    const EditorSelection& Selection() const {
        return const_cast<EditorHost*>(this)->Selection();
    }
    // Первичная сущность объектом. Здесь, а не в EditorSelection: выбор хранит
    // НОМЕРА и о сцене не знает — между выделением и обращением её могли
    // перезагрузить, и объект по указателю оказался бы чужим.
    virtual GameObject SelectedObject() = 0;

    // --- префабы (переиспользуемые сущности-поддеревья) ---
    // Сохраняет сущность (с детьми) в .sageprefab; false + err при ошибке.
    virtual bool SaveSelectedAsPrefab(const std::filesystem::path& path, std::string& err) = 0;
    // Инстанцирует префаб из файла в сцену (новые id), выделяет корень. Возвращает
    // id корня инстанса или -1 при ошибке.
    virtual int InstantiatePrefab(const std::filesystem::path& path) = 0;
    // Объект сцены (с детьми) — новым префабом в папке проекта: объект
    // перетаскивают из иерархии в панель Assets. Имя — по объекту, занятое —
    // с номером. Возвращает путь файла (пусто — не вышло, причина в err).
    virtual std::filesystem::path SaveObjectAsPrefab(int objectId, const std::filesystem::path& folder,
                                                     std::string& err) = 0;

    // --- проект и файлы сцен ---
    virtual Project& CurrentProject() = 0;
    virtual bool LoadSceneFromFile(const std::filesystem::path& path) = 0;
    // Пользовательское открытие: сначала разрешить несохранённые изменения.
    virtual void OpenSceneWithPrompt(const std::filesystem::path& path) = 0;
    virtual bool SaveSceneToFile(const std::filesystem::path& path) = 0;
    virtual bool SaveSceneAs(const std::filesystem::path& path, const std::string& name) = 0;
    virtual bool CanSaveSceneDocument() = 0;
    // Создать пустой проект: папки, файл проекта и первая сцена scenes/main.sage
    // с объектом-солнцем.
    virtual bool CreateProject(const std::string& dir, const std::string& name,
                               std::string& err) = 0;
    virtual bool OpenProject(const std::string& path, std::string& err) = 0;
    // Упаковывает открытый проект в готовую к запуску игру (SagePlayer + ассеты).
    // false + err при ошибке. Нужен панели диалогов (Build Game...).
    virtual bool BuildGame(const std::filesystem::path& outputDir, std::string& err) = 0;
    // То же в фоне: окно сборки следит за Builder() и рисует полосу хода.
    // targetId — ID профиля (BuildTargetInfo::Id); пустой — нативная платформа.
    virtual bool StartBuildGame(const std::filesystem::path& outputDir, std::string& err,
                                const std::string& targetId = {}) = 0;
    // Целевые платформы сборки (все три профиля, с доступностью runtime).
    virtual std::vector<BuildTargetInfo> BuildTargets() const = 0;
    virtual class GameBuilder& Builder() = 0;
    // Есть ли у проекта хоть одна сцена. Окно сборки спрашивает это ДО
    // нажатия: игры без сцены не бывает, и узнать об этом надо раньше, чем
    // будут скопированы пятьдесят мегабайт файлов.
    virtual bool HasAnyScene() const = 0;
    virtual std::filesystem::path& AssetsCwd() = 0; // текущая папка панели Assets

    // Попросить открыть диалог по его имени ("Open Scene", "Save Scene As",
    // "New Project", "Open Project", "Build Game"). Строкой, а не методом на
    // каждый: диалоги живут в одной панели (DialogsPanel), их список правят
    // чаще, чем интерфейс хоста, и заводить виртуальный метод под каждый значит
    // трогать всех, кто видит EditorHost, ради одной кнопки.
    virtual void RequestDialog(const char* id) = 0;

    // --- ДЕЙСТВИЯ НАД СЦЕНОЙ, а не диалоги ----------------------------------
    //
    // «Сохранить» и «Новая сцена» ПРОСИЛИ ДИАЛОГ с таким именем — а диалогов с
    // такими именами нет: DialogsPanel знает «Сохранить как», «Открыть сцену»,
    // «Открыть проект» и «Собрать игру». ImGui::OpenPopup для окна, которого
    // никто не начинает, молчит, и кнопки в верхней панели просто НИЧЕГО не
    // делали — ни звука, ни строки в консоли. Действие обязано быть вызовом
    // действия, а не просьбой открыть окно, которого нет.
    //
    // SaveCurrentScene сама решает, нужен ли диалог: сцена, ни разу не
    // сохранённая, спросит имя («Сохранить как»), остальные пишутся на месте.
    virtual void SaveCurrentScene() = 0;
    // Новая сцена. Несохранённую текущую сначала предложит сохранить.
    virtual void NewSceneWithPrompt() = 0;

    // Гибкая конфигурация игры (EngineConfig) — редактируется панелью Settings,
    // сохраняется в <проект>/sage.cfg, Build Game кладёт её в собранную игру.
    virtual sage::EngineConfig& Settings() = 0;

    // --- Раскладка управления проекта -------------------------------------
    //
    // ДОКУМЕНТ, а не работающий ввод: здесь объявлены действия игры и их
    // привязки, но кадры этой системе никто не считает — её содержимое
    // сохраняется в <проект>/input.sageinput и применяется к настоящему вводу
    // при запуске игры (в Play-режиме и в собранной игре одинаково).
    //
    // Отдельно от EngineConfig намеренно: качество картинки настраивает тот,
    // кто играет, а раскладку — тот, кто делает игру. Одно живёт в sage.cfg и
    // правится игроком, другое принадлежит проекту.
    virtual sage::input::InputSystem& ProjectInput() = 0;
    // Записать раскладку в <проект>/input.sageinput. false — проект не открыт
    // или файл не записался.
    virtual bool SaveProjectInput() = 0;
    // Перечитать раскладку с диска, потеряв несохранённые правки.
    virtual bool ReloadProjectInput() = 0;
    // Есть ли несохранённые правки раскладки — панель показывает это звёздочкой
    // и не даёт уйти молча.
    virtual bool ProjectInputDirty() const = 0;
    virtual void SetProjectInputDirty(bool dirty) = 0;

    // События ввода ТЕКУЩЕГО кадра — панели «Управление», чтобы поймать
    // клавишу, которую человек назначает. Взять их больше неоткуда: назначение
    // работает только «нажмите то, что хотите», а не выбором из списка в
    // сто пунктов.
    virtual const std::vector<sage::input::InputEvent>& FrameInputEvents() const = 0;

    // Короткое сообщение в статус-баре (обратная связь панелей/плагинов).
    virtual void SetStatusMessage(const std::string& message) = 0;

    // Открыть редактор девятины (кнопка у поля с пометкой
    // PartField::Widget::NineSliceBorder). С элементом — правит нарезку ЭТОГО
    // элемента вживую; без него — только картинку и её .sage9.
    struct NineSliceTarget {
        int ElementId = 0;        // 0 — без элемента
        std::string PartId;       // часть: "image", "fill", "range", "interactable"...
        std::string BorderKey;    // ключ поля нарезки: "sliceBorder", "hoverLook.sliceBorder"
        std::string ImagePath;    // картинка, если элемента нет
    };
    virtual void OpenNineSliceEditor(const NineSliceTarget& target) = 0;

    // Открыть клип в инструменте анимации. Двойной щелчок по файлу — то же
    // действие, что «открыть сцену» или «поставить префаб»: файл знает, чем
    // его открывают, и спрашивать об этом человека незачем.
    virtual void OpenAnimationClip(const std::string& clipPath) = 0;
    // Открыть граф SAGE AI в редакторе графов (путь на диске).
    virtual void OpenAiGraph(const std::string& graphPath) = 0;
    // Открыть граф анимации (.sageanimgraph, путь на диске) в окне Animation
    // Graph пространства Animation; играет он на выбранном объекте.
    virtual void OpenAnimGraph(const std::string& graphPath) = 0;
    // Сцена предпросмотра пространства Animation (animws/AnimStage.h): копия
    // цели, на которой играют клипы, граф, слои и правка позы. nullptr — нет.
    virtual class AnimStage* AnimationStage() { return nullptr; }
    // Граф предпросмотра ведёт окно графа (открыто, граф загружен).
    virtual bool AnimGraphPreviewActive() const { return false; }
    // РЕСУРС АНИМАЦИИ ОБЪЕКТА — В РЕДАКТОР одним действием (кнопки компонентов
    // в Inspector): пространство Animation, объект — цель предпросмотра,
    // ресурс открыт там, где он правится (клип — в таймлайне, граф — в окне
    // графа).
    virtual void EditAnimation(int objectId, const std::string& resource) { (void)objectId; (void)resource; }
    // Создать клип объекту, назначить его и открыть: skeletal — свой .sageanim
    // в Animation, иначе .sageclip в Property Animator. false — не создан.
    virtual bool CreateAnimationClip(int objectId, bool skeletal) { (void)objectId; (void)skeletal; return false; }
    // Инструмент рабочего пространства рисует в Inspector СВОЙ выделенный
    // элемент (узел графа анимации) вместо объекта. true — нарисовал, и
    // инспектор объекта в этом кадре не нужен. Выбор объекта это отменяет.
    virtual bool DrawToolInspector() { return false; }
    // Открыть граф Visual Scripting в его редакторе (путь на диске).
    virtual void OpenVisualScript(const std::string& graphPath) = 0;
    // Открыть окно Tween на твине объекта (индекс в его TweenComponent) и
    // сразу сделать то, ради чего открыли: показать меню свойств или сыграть.
    enum class TweenOpen { Edit, AddProperty, Play };
    virtual void OpenTween(int objectId, int tweenIndex, TweenOpen what) = 0;

    // Текущее рабочее пространство (см. EditorTypes.h). Панель спрашивает его,
    // когда ей есть что делать по-разному: холст интерфейса, например, не
    // рисует гизмо сцены.
    virtual EditorWorkspace Workspace() const = 0;
    virtual void SetWorkspace(EditorWorkspace workspace) = 0;

    // --- ТЕКУЩИЙ ИНТЕРФЕЙС -------------------------------------------------
    //
    // Вёрстка идёт ВНУТРИ одного интерфейса (объект с
    // sage::ui::InterfaceComponent). Панели — дерево, холст, инспектор —
    // спрашивают его здесь, а не решают каждая по-своему: иначе дерево
    // показывало бы один интерфейс, а холст рисовал другой.
    //
    // -1 — интерфейса нет вовсе; 0 — особый случай «элементы без интерфейса»
    // (их собирают кодом и скриптом), см. UiScope().
    virtual int CurrentInterfaceId() const = 0;
    virtual void SetCurrentInterface(int id) = 0;

    // --- ДОКУМЕНТ ИНТЕРФЕЙСА ------------------------------------------------
    //
    // Пространство «Интерфейс» правит ФАЙЛ .sageui, а не сцену: пока оно на
    // экране, CurrentScene() — это документ (главный контейнер и его
    // элементы), а сцена уровня ждёт в стороне со своей историей правок. В
    // сцене интерфейс — один объект со ссылкой на файл (InterfaceComponent::
    // Source), и его содержимое там не правится.
    //
    // Открыть файл (ссылка на ассет) в пространстве «Интерфейс».
    virtual bool OpenInterface(const std::string& assetRef) = 0;
    // Открыть картинку в редакторе спрайтов (пункт меню картинки в Assets).
    virtual void OpenSpriteEditor(const std::string& assetRef) = 0;
    // Открыть интерфейс объекта сцены. Интерфейс старого вида (элементы прямо
    // в сцене) сначала выносится в свой файл.
    virtual bool OpenInterfaceObject(int objectId) = 0;
    // Новый пустой документ (без файла: файл появится при сохранении).
    virtual void NewInterfaceDocument() = 0;
    virtual bool SaveInterfaceDocument() = 0;
    // Ссылка на файл открытого документа; пусто — документ без файла или его нет.
    virtual const std::string& InterfaceDocumentPath() const = 0;
    virtual bool HasInterfaceDocument() const = 0;
    virtual bool InterfaceDocumentDirty() const = 0;

    // Область работы для расчётов интерфейса: в пространстве вёрстки — только
    // текущий интерфейс, в пространстве сцены — всё, как в игре.
    virtual sage::ui::UIScope UiScope() const = 0;

    // --- undo/redo ---
    // Подмешать в публичные переменные объекта то, что объявил его скрипт
    // (см. sage/vars/ScriptVars.h). Зовётся инспектором ПЕРЕД показом секции:
    // .lua правят и снаружи редактора, и переменная, добавленная в скрипт
    // минуту назад, обязана появиться сама, а не после переназначения файла.
    //
    // В хосте, а не в панели: путь скрипта разрешается корнем ПРОЕКТА, и знание
    // о том, где лежат ассеты, панели инспектора не принадлежит.
    // Что с рендером не так — одной строкой, для показа В КАДРЕ. Пусто — всё в
    // порядке. Человек, у которого чёрный вьюпорт, смотрит во вьюпорт, а не в
    // консоль: «не понятно из-за чего» начинается ровно с молчания на экране.
    virtual const std::string& RenderWarning() const = 0;

    virtual void MergeScriptVars(GameObject object) = 0;

    virtual void PushUndoSnapshot() = 0;
    virtual void ApplyUndoableChange(const std::function<bool()>& change) = 0;
    // Отмена и повтор — с верхней панели и по горячим клавишам. Есть ли что
    // отменять, спрашивают отдельно: кнопка, которая живая и ничего не делает,
    // читается как поломка, а погашенная честно говорит «здесь пусто».
    virtual void Undo() = 0;
    virtual void Redo() = 0;
    // Есть ли что отменять, и трекинг «размазанных» правок (перетаскивание
    // ползунка, набор текста) — у самой истории (см. EditorHistory.h). Push и
    // TrackLastImGuiItem остаются здесь: первый помечает сцену изменённой, а
    // второй знает про ImGui, и истории ни то, ни другое не принадлежит.
    virtual EditorHistory& History() = 0;
    const EditorHistory& History() const { return const_cast<EditorHost*>(this)->History(); }
    // Обёртка над Capture/Commit для только что нарисованного ImGui-виджета.
    virtual void TrackLastImGuiItem() = 0;

    // --- сущности ---
    virtual GameObject CreateCubeEntity(const std::string& name) = 0;
    // Создаёт объект по ключу КАТАЛОГА (editor/src/ObjectCatalog.h): "empty",
    // "shape.cube", "light.spot", "fx.particles.fire", "ui.interface", …
    // Возвращает id созданного объекта или -1, если ключ неизвестен.
    //
    // Ключом, а не набором методов на каждый пункт: список объектов правят
    // часто, и каждый новый пункт иначе означал бы новый виртуальный метод в
    // интерфейсе, который видят все панели. Снимок для отмены делает сам.
    virtual int CreateCatalogObject(const std::string& id) = 0;
    virtual void DuplicateSelected() = 0;
    virtual void DeleteSelected() = 0;

    // --- Play-режим ---
    virtual EditorPlayState GetPlayState() const = 0;
    virtual bool InPlayMode() const = 0;
    // Игра идёт отдельным окном SagePlayer (режим Window панели Game). Это не
    // Play-режим редактора: сцена и ввод редактора остаются как при правке.
    virtual bool ExternalGameRunning() const = 0;
    // Физика идущей игры; nullptr вне Play. Инспектору — показать, кто сейчас
    // в зоне триггера.
    virtual PhysicsScene* PlayPhysics() = 0;
    // Движок скриптов идущей игры; nullptr вне Play. Отладчику ИИ — живые
    // задачи и их переменные.
    virtual ScriptEngine* PlayScripts() = 0;

    // ПЕРЕСТАВИТЬ ФИЗИЧЕСКОЕ ТЕЛО ТУДА, КУДА ЕГО ПОСТАВИЛИ МЫШЬЮ.
    //
    // Пока игра идёт, хозяин положения — физика: каждый шаг она пишет позу тела
    // в Transform. Поэтому гизмо во вьюпорте двигал объект ровно на один кадр —
    // на следующем тот возвращался, будто мышь ничего не делала, и это читалось
    // как «во время игры двигать нельзя». А двигать надо: половина проверок в
    // игре — это «подвинуть ящик под игрока и посмотреть, что будет».
    //
    // Зовётся ПОСЛЕ правки Transform. Без игры и без тела — ничего не делает.
    virtual void SyncBodyToTransform(GameObject object) = 0;
    virtual void StartPlay() = 0;
    virtual void PausePlay() = 0;
    // ШАГ НА ОДИН КАДР — только на паузе.
    //
    // ЗАЧЕМ. На паузе игра стоит, и это единственное состояние, в котором её
    // можно РАЗГЛЯДЕТЬ. Но вопросы к ней обычно про движение: почему тело
    // проваливается сквозь пол, на каком кадре срабатывает триггер, куда
    // улетает снаряд. Ответить на них, наблюдая работающую игру, нельзя —
    // всё происходит за доли секунды; а полный запуск заново ставит тот же
    // вопрос с начала. Шаг двигает мир ровно на один кадр и снова
    // останавливает: то же, что «промотать по кадрам» у видео.
    virtual void StepPlay() = 0;
    virtual void ResumePlay() = 0;
    virtual void StopPlay() = 0;

    // --- общее состояние инструментов (делят тулбар и вьюпорт) ---
    //
    // РЕЖИМ «ТОЛЬКО ВЫБОР» — ноль. У ImGuizmo нет операции с таким значением
    // (TRANSLATE=7, ROTATE=120, SCALE=896 — все ненулевые), и это ровно то,
    // что нужно: манипулятора нет вообще. Без такого режима ручки гизмо
    // постоянно висят на выбранном объекте и перехватывают клики — выбрать
    // соседний предмет, стоящий за стрелкой, было нечем.
    static constexpr int kGizmoSelectOnly = 0;

    // ИНСТРУМЕНТЫ — ОДИН ОБЪЕКТ (см. EditorTools.h), а не двенадцать ссылочных
    // методов здесь: гизмо, оси, привязка и её шаг, сетка, габариты, режим
    // показа и настройки вёрстки — единый набор, который тулбар, вьюпорт и
    // редактор интерфейса правят сообща.
    virtual EditorTools& Tools() = 0;
    const EditorTools& Tools() const { return const_cast<EditorHost*>(this)->Tools(); }

    // Настройки инструментов вёрстки: сетка, привязки, подписи расстояний.
    // Одни на редактор — их читает редактор интерфейса и операции над
    // выделением (см. UIToolSettings.h).
    //
    // РЕЖИМА ВЁРСТКИ ЗДЕСЬ БОЛЬШЕ НЕТ. Раньше рядом стоял UIEditMode(): он
    // превращал ВЬЮПОРТ в холст интерфейса, отбирая у него клик, гизмо и полёт
    // камеры. Это и был главный дефект прежней вёрстки — она жила не в своём
    // окне, а поверх чужого, поэтому её приходилось включать и выключать, а
    // включённой она мешала работать со сценой. Теперь интерфейс верстается в
    // своём окне (панель «Интерфейс»), где показан игровой кадр в его
    // собственном разрешении, и никакого режима для этого не нужно.

    // Создать элемент интерфейса по имени заготовки (sage::ui::PresetNames).
    // Новый элемент становится дочерним к выделенному элементу — интерфейс
    // собирается из вложенных прямоугольников, и это самый частый шаг.
    virtual GameObject CreateUIEntity(const std::string& preset) = 0;

    // Режим правки КОЛЛАЙДЕРА: гизмо масштаба тянет форму столкновения, а не
    // сам объект. Отдельным режимом, а не ещё одной операцией гизмо: масштаб
    // объекта и размер его коллайдера — разные величины, и путать их нельзя.
    // Размеры коллайдера правились только числами в инспекторе — то есть
    // подбирались вслепую, сверяясь с зелёным каркасом во вьюпорте.
    virtual bool& ColliderEditMode() = 0;

    // --- инструменты над выделением ---------------------------------------
    //
    // Всё это делалось руками через поля Transform: подвести камеру к объекту,
    // посадить объект на поверхность, выстроить несколько объектов по одной
    // линии. Каждая операция — арифметика в уме и несколько попыток.

    // Подвести камеру так, чтобы выделенное поместилось в кадр (клавиша F).
    // Без выделения — ничего не делает.
    virtual void FocusSelected() = 0;

    // Опустить выделенное на первую поверхность под ним (клавиша End).
    // Объект встаёт НИЗОМ своей габаритной коробки на точку попадания, а не
    // центром: иначе куб наполовину утонул бы в полу.
    virtual void DropSelectedToSurface() = 0;

    // Выровнять выделенные по оси axis (0=X, 1=Y, 2=Z) по первичной сущности.
    // Для одного выделенного смысла не имеет и ничего не делает.
    virtual void AlignSelection(int axis) = 0;

    // Габаритная коробка выделенного в МИРОВЫХ координатах. false — выделения
    // нет или у него нет геометрии (пустышка, свет).
    virtual bool SelectionBounds(glm::vec3& outMin, glm::vec3& outMax) = 0;

    // --- вьюпорт/камера ---
    virtual Camera& EditorCamera() = 0;
    // Показатели сцены — те же, что в строке состояния (FPS, память, вызовы
    // отрисовки, треугольники, объекты): информационный слой вьюпорта берёт
    // их отсюда, а не считает второй раз.
    struct SceneStatsInfo {
        float Fps = 0.0f;
        double MemoryGb = 0.0;
        int DrawCalls = 0;
        long long Triangles = 0;
        int Objects = 0;
    };
    virtual SceneStatsInfo SceneStats() const { return {}; }
    virtual const glm::mat4& ViewMatrix() const = 0;
    virtual const glm::mat4& ProjMatrix() const = 0;
    // Сырое число бэкенда для ImGui::Image — единственная легальная дверь
    // наружу (см. rhi::Texture2D::NativeHandle). Панель показывает кадр сцены
    // сторонним API, и это бэкенд-специфично по своей природе.
    virtual uint64_t SceneTexture() const = 0;
    virtual void SetViewportSize(int w, int h) = 0;    // панель сообщает размер под FBO

    // --- Мультивьюпорт ------------------------------------------------------
    //
    // Панель раскладывает виды и говорит хосту, что и какого размера рисовать;
    // сам рендер идёт в начале СЛЕДУЮЩЕГО кадра — там, где живёт графический
    // контекст. Кадр задержки здесь был всегда (SetViewportSize работает так же
    // с самого начала), и на глаз он незаметен: раскладку меняют редко.
    struct ViewRequest {
        bool Active = false;
        int W = 0, H = 0;
        bool Ortho = false;        // ортогональный вид (сверху/спереди/сбоку)
        glm::mat4 View{1.0f};
        glm::mat4 Proj{1.0f};
        glm::vec3 EyePos{0.0f};
    };
    static constexpr int kMaxViews = 4;
    virtual void SetViewRequests(const ViewRequest* requests, int count) = 0;
    virtual uint64_t ViewTexture(int slot) const = 0;

    // --- ПРЕВЬЮ ВЫБРАННОЙ КАМЕРЫ --------------------------------------------
    //
    // Запрос ОДНОРАЗОВЫЙ, на один кадр: пока вьюпорт показывает карточку, он
    // просит кадр каждый кадр, а закрытая панель (или снятое выделение)
    // перестаёт просить — и лишний проход сцены исчезает сам, без отдельного
    // «выключить превью». entityId < 0 — не рисовать.
    virtual void RequestCameraPreview(int entityId, int w, int h) = 0;
    virtual uint64_t CameraPreviewTexture() const = 0;

    // Открыть файл ТЕМ, ЧЕМ ЕГО ОТКРЫВАЕТ СИСТЕМА (.lua, .vert, .frag, .json).
    //
    // Встроенного редактора кода в SAGE больше нет. Он был отдельным текстовым
    // редактором со своей подсветкой, поиском, отменой и раскладкой кареток —
    // то есть вторым редактором внутри редактора сцен, который всегда
    // проигрывал бы тому, что у человека уже установлено: ни автодополнения,
    // ни перехода к определению, ни привычных горячих клавиш, ни его настроек.
    // Горячая перезагрузка от этого не страдает: движок следит за ФАЙЛОМ и
    // перечитывает его, кто бы его ни сохранил.
    //
    // Сначала пробуется ВЫБРАННЫЙ редактор кода (Окно > Редактор кода:
    // VS Code, CLion, Sublime…), и только если его нет — системная ассоциация.
    // line > 0 — попросить редактор встать на эту строку: ошибка в скрипте
    // приходит как «hero.lua:42», и искать строку глазами после открытия — та
    // самая работа, которую должен делать редактор.
    //
    // false — открыть не удалось ничем. Отказ обязан быть виден: молчащий
    // двойной клик неотличим от сломанного редактора.
    virtual bool OpenFileInSystemEditor(const std::filesystem::path& path, int line = 0) = 0;
    // u,v в [0..1] — выбор сущности лучом. additive (Ctrl) — добавить/убрать из набора.
    virtual void PickAtViewport(float u, float v, bool additive = false) = 0;
    // То же, но ЯВНЫМИ матрицами вида и проекции. Нужно, когда активен не
    // главный слот раскладки или он показывает ортогональный вид: у панели
    // матрицы свои, а PickAtViewport берёт всегда матрицы главного слота.
    // Ассет, брошенный МЫШЬЮ во вьюпорт (из панели Assets или из проводника).
    //
    // Это отдельная операция, а не «выбрать файл и нажать кнопку»: смысл
    // перетаскивания именно в том, ГДЕ отпустили. Модель и префаб встают на
    // поверхность под курсором, материал назначается тому объекту, на который
    // его уронили. Возвращает false, если ронять было нечего (тип файла не
    // ставится в сцену) — панель по этому ответу решает, показывать ли отказ.
    virtual bool DropAssetAtViewport(const glm::mat4& view, const glm::mat4& proj, float u,
                                     float v, const std::filesystem::path& asset) = 0;

    // Ассет, бро́шенный НА СУЩНОСТЬ (иерархия): материал красит её, скрипт
    // вешается на неё, модель заменяет её меш. Тип файла и решает, что значит
    // «применить», — спрашивать об этом человека нечестно: он уже показал
    // мышью и что, и куда.
    virtual bool ApplyAssetToEntity(int entityId, const std::filesystem::path& asset) = 0;

    // Ассет, бро́шенный в СПИСОК сцены: модель или префаб становятся новым
    // объектом в начале координат. Точки под курсором в списке нет, поэтому
    // место то же, что у создания через меню Entity.
    virtual bool AddAssetToScene(const std::filesystem::path& asset) = 0;

    // Выделить всё, что попало в ПРЯМОУГОЛЬНИК вьюпорта (рамка выделения).
    // Координаты — доли от размера вьюпорта, как у PickAtViewport; порядок
    // углов любой. Считается ЭКРАННАЯ коробка объекта: обводя рамкой, человек
    // смотрит на картинку, а не на то, где проходит луч.
    virtual void SelectInViewportRect(const glm::mat4& view, const glm::mat4& proj,
                                      float u0, float v0, float u1, float v1,
                                      bool additive) = 0;

    virtual void PickAtViewportWith(const glm::mat4& view, const glm::mat4& proj, float u, float v,
                                    bool additive) = 0;

    // --- панель Game (игровое окно: рендер от Primary-камеры сцены) ---
    virtual uint64_t GameTexture() const = 0;
    virtual void SetGameViewportSize(int w, int h) = 0;
    virtual bool HasPrimaryCamera() = 0;

    // --- выбор в Assets (нужен Inspector'у для назначения материала) ---
    virtual const std::filesystem::path& SelectedAssetPath() const = 0;

    // Звуковое устройство редактора. Одно на весь редактор и живёт всегда, а
    // не только в Play: им работает и кнопка «Послушать» у компонента, и
    // проигрыватель звуковых файлов. Может быть «немым» (нет звуковой карты) —
    // тогда вызовы безопасно ничего не делают, см. AudioEngine::IsAvailable.
    // nullptr не возвращает.
    virtual AudioEngine* Audio() = 0;

    // --- ЗАМОК ПАНЕЛИ СВОЙСТВ -----------------------------------------------
    //
    // ЗАЧЕМ. Чтобы перетащить текстуру из Assets в слот материала, по ней надо
    // сначала НАЖАТЬ — а нажатие меняет выбранный ассет, и панель свойств
    // послушно уезжает с материала на эту самую текстуру. Слота, в который
    // тащили, к моменту отпускания кнопки уже нет. Так это и описал человек:
    // «случайно кликаю и всё сбивается, и невозможно так сделать». Обойти это
    // было НЕЧЕМ: панель следовала за выбором всегда.
    //
    // Замок разрывает именно эту связь и только её: выбор в Hierarchy и Assets
    // работает по-прежнему (подсветка, контекстное меню, перетаскивание), а
    // панель свойств продолжает показывать то, что показывала в момент запирания.
    //
    // Что именно показывать, панель спрашивает через Inspected*, а не через
    // Selected*: иначе замок пришлось бы помнить в каждом из полутора десятков
    // мест, которые читают выбор, — и первое же забытое место открывало бы
    // панель заново.
    virtual bool InspectorLocked() const = 0;
    virtual void SetInspectorLocked(bool locked) = 0;
    virtual GameObject InspectedObject() = 0;
    virtual const std::filesystem::path& InspectedAssetPath() const = 0;

    // Показать файл в панели Assets: перейти в его папку, выделить его и
    // открыть панель, если её закрыли. Слот ассета отвечает этим на вопрос «а
    // где он лежит?» — иначе на него отвечали поиском по дереву проекта,
    // держа имя из слота в голове.
    virtual void ShowAssetInPanel(const std::filesystem::path& path) = 0;

    // Открыть окно настроек движка. Нужно панелям, у которых настройка лежит
    // «через дорогу»: объёмный свет ищут в разделе тумана, а живёт он в
    // настройках движка, потому что это цена кадра, а не свойство сцены.
    virtual void ShowSettingsWindow() = 0;

    // --- Видимость панелей одной ручкой -------------------------------------
    //
    // Понадобилась верхней панели быстрого доступа: она включает и выключает
    // окна кнопками, и делать это через десяток отдельных методов значило бы
    // дописывать в интерфейс по методу на каждую новую панель. Флаг у панели
    // всё равно один и тот же — тот, что рисует крестик на её вкладке.
    virtual bool& PanelVisible(EditorPanel panel) = 0;

    // Реестр панелей (PanelRegistry.h): новая панель — одна регистрация здесь,
    // без правки EditorLayer. Через него же модуль или плагин добавляет своё окно.
    virtual sage::editor::PanelRegistry& Panels() = 0;

    // Что открыто сейчас: имя текущей сцены (файл, а если она ещё не сохранена
    // — имя из самой сцены) и признак несохранённых правок. Раньше это знала
    // только строка состояния внизу; верхней панели оно нужно ровно затем же —
    // подписать кнопку Play тем, что именно она запустит.
    virtual std::string CurrentSceneName() const = 0;
    virtual bool SceneDirty() const = 0;

    // Панель Assets удалила файлы или папки. Редактор отпускает то, что на
    // них ссылалось: открытая сцена остаётся в окне, но уже без файла
    // (Ctrl+S спросит, куда сохранить, а не воскресит удалённое), стартовая
    // сцена проекта снимается, база ассетов забывает удалённое.
    virtual void AssetsDeleted(const std::vector<std::filesystem::path>& paths) = 0;
};
