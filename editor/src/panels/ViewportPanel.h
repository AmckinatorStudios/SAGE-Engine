#pragma once

#include <string>
#include <utility>
#include <vector>

#include "sage/scene/ScaleLock.h"

#include <glm/glm.hpp>

#include "imgui.h"
#include "../RectSelect.h"
#include "../ViewGizmo.h"
#include "../gizmo/ColliderHandles.h"
#include "../gizmo/LightGizmo.h"
#include "ViewportToolbarRules.h"


class EditorHost;
class GameObject;
class Camera;
struct Transform;

// Панель Viewport — картинка сцены (редакторская камера) + всё интерактивное:
// полёт камеры (ПКМ+WASDQE), гизмо ImGuizmo (W/E/R), пикинг ЛКМ. Режим гизмо,
// snap, пространство, сетка и режим рендера — ОБЩЕЕ состояние редактора
// (EditorHost), которым также управляет верхний тулбар; панель их лишь читает
// и применяет. Свои — только эфемерные флаги взаимодействия.
class ViewportPanel {
public:
    // windowId — имя окна в раскладке пространства (сцена — «Viewport»).
    void Draw(EditorHost& host, bool* open, const std::string& windowId = "Viewport");

    // Просит вывести таб Viewport вперёд (несколько кадров SetNextWindowFocus —
    // одноразовый проигрывает раскладке доков). По умолчанию активно на старте:
    // Viewport — рабочая панель (пикинг/гизмо/аутлайн), редактор должен
    // открываться на ней, а не на «игровом окне» Game.
    void RequestFocus() { m_focusFrames = 3; }
    // Вид камеры редактора по умолчанию — им редактор открывается, к нему
    // возвращает «Сбросить камеру».
    static void ResetCamera(Camera& camera);

    // --- Раскладка видов ----------------------------------------------------
    //
    // Один вьюпорт заставляет крутить камеру ради каждой проверки «а ровно ли
    // стоит», и на глаз в перспективе это всё равно не проверить: у неё нет
    // прямых углов. Ортогональные виды сверху/спереди/сбоку отвечают на такие
    // вопросы сразу — за это их и держат во всех редакторах.
    enum class Layout { Single, TwoColumns, Quad };
    enum class ViewKind { Perspective, Top, Front, Side };

    struct OrthoView {
        // Центр видимой области в МИРЕ и высота кадра в мировых единицах.
        // Не камера с позицией и поворотом: у ортогонального вида нет ни того,
        // ни другого — есть плоскость, по которой ездят, и масштаб.
        glm::vec3 Center{0.0f};
        float Height = 20.0f;
    };

private:
    // Рамка выделения ЛКМ по пустому месту (см. editor/src/RectSelect.h).
    sage::editor::rectselect::State m_rect;
    int m_terrainStrokeEntity=-1;
    sage::editor::vptools::TerrainStroke m_terrainStroke;
    // Гизмо осей в углу вида (см. editor/src/ViewGizmo.h).
    sage::editor::viewgizmo::State m_viewGizmo;

    // Бросок ассета во вьюпорт: приём сидит на item'е картинки, а постановка
    // происходит ниже по кадру, где уже посчитаны матрицы активного вида.
    struct PendingDrop {
        bool Active = false;
        std::vector<std::string> Paths;
        ImVec2 Pos{0.0f, 0.0f};
    };
    // Вращение вокруг точки средней кнопкой (см. ViewportPanel.cpp).
    bool m_cameraOrbiting = false;
    bool m_wasOrbiting = false;
    glm::vec3 m_orbitPivot{0.0f};
    PendingDrop m_pendingDrop;
    // Почему у выбранного нет ручек масштаба (None — есть); подсказка у вида.
    sage::scene::ScaleLock m_scaleLockHint = sage::scene::ScaleLock::None;

    // Инструменты — ВИДЖЕТОМ ПОВЕРХ вьюпорта (ViewportTools.cpp): чем работаем,
    // в каких осях, привязка, сетка и правка коллайдера, «…». origin — левый
    // верхний угол области видов, cellWidth — ширина вида, в которой лежит
    // строка (узко — группы переносятся).
    void DrawToolsOverlay(EditorHost& host, ImVec2 origin, ImVec2 cellSize);

    // ИНФОРМАЦИОННЫЙ СЛОЙ вида (ViewportPanel_Info.cpp): вид, выделение,
    // камера, статистика — пассивным текстом в левом нижнем углу, в обход
    // превью камеры и подсказок. Возвращает занятый прямоугольник (пустой —
    // слой не нарисован), чтобы подсказки ниже обошли его.
    sage::editor::vptools::Box DrawInfoOverlay(EditorHost& host, int slot, ViewKind kind, ImVec2 pos, ImVec2 cell,
                                               int viewCount);
    sage::editor::vptools::OverlayPrefs& OverlayPrefsRef();

    // --- КАРТОЧКА ПРЕВЬЮ ВЫБРАННОЙ КАМЕРЫ -----------------------------------
    //
    // Пока выбрана камера, в углу вида показывается то, что она видит. Иначе
    // навести её нечем: в сцене камера — проволочная пирамидка, по которой
    // кадр не прочитать, а панель Game показывает ДРУГУЮ камеру (Primary), то
    // есть ту, с которой начнётся игра.
    //
    // Карточка ПЕРЕТАСКИВАЕТСЯ и прилипает к любому из четырёх углов: какой
    // угол свободен, знает только тот, кто смотрит на свою сцену, — в одной
    // работа идёт слева внизу, в другой там стоит дом. Выбор запоминается между
    // запусками.
    void DrawCameraPreview(EditorHost& host, ImVec2 viewMin, ImVec2 viewMax);

    // --- УПРАВЛЕНИЕ КАМЕРОЙ ОТ ЕЁ ЛИЦА --------------------------------------
    //
    // Камеру ставят не «куда-нибудь», а ТУДА, ОТКУДА НУЖНЫЙ КАДР, и подобрать
    // это гизмо нельзя: тянешь стрелку, смотришь в карточку, тянешь снова.
    // В режиме управления камера редактора встаёт НА эту камеру, летает как
    // обычно (ПКМ + WASD), а объект камеры повторяет её движение — то есть
    // кадр наводят, глядя прямо в него.
    //
    // Выход возвращает вид редактора туда, где он был: человек попал сюда из
    // своей рабочей точки и ожидает вернуться в неё, а не остаться висеть там,
    // куда увёл камеру.
    void StartPilot(EditorHost& host, int cameraId);
    void StopPilot(EditorHost& host);
    void SyncPilotCamera(EditorHost& host);   // камера редактора -> объект камеры
    void DrawSnapMenu(EditorHost& host);     // шаги привязки (только при включённой)
    void DrawSnapSteps(EditorHost& host);    // содержимое окна шагов
    void DrawMoreMenu(EditorHost& host);     // редкие инструменты, виды, слой информации
    // Рисует один вид раскладки в текущем регионе. Возвращает true, если курсор
    // над ним (для взаимодействия).
    bool DrawViewImage(EditorHost& host, int slot, ViewKind kind, ImVec2 size, ImVec2& outPos);
    static glm::mat4 OrthoViewMatrix(ViewKind kind, const glm::vec3& center);
    static const char* ViewKindName(ViewKind kind);

public:
    // Экранный прямоугольник АКТИВНОГО вида, снятый в этом кадре. Нужен
    // самопроверке: она щёлкает мышью по вьюпорту по-настоящему (см.
    // EditorLayer::TickInputProbe), а чтобы щёлкнуть, надо знать куда.
    ImVec2 ViewMin() const { return m_lastViewMin; }
    ImVec2 ViewMax() const { return m_lastViewMax; }
    // Для самопроверки строки инструментов и слоя информации.
    ImVec2 ToolsMin() const { return m_toolsMin; }
    ImVec2 ToolsMax() const { return m_toolsMax; }
    bool SnapFieldShown() const { return m_snapFieldShown; }
    bool ColliderButtonEnabled() const { return m_colliderButtonEnabled; }
    sage::editor::vptools::OverlayPrefs& Overlay() { return OverlayPrefsRef(); }
    // 1 — один вид, 2 — две колонки, 4 — четыре (для самопроверки раскладок).
    void SetViewCountForTest(int n) {
        m_layout = n >= 4 ? Layout::Quad : n == 2 ? Layout::TwoColumns : Layout::Single;
    }
    const sage::editor::vptools::Box& InfoRect(int slot) const { return m_infoRect[slot & 3]; }
    const std::vector<std::string>& InfoLines(int slot) const { return m_infoLines[slot & 3]; }

private:
    ImVec2 m_lastViewMin{0.0f, 0.0f};
    ImVec2 m_lastViewMax{0.0f, 0.0f};

    Layout m_layout = Layout::Single;
    ViewKind m_kinds[4] = {ViewKind::Perspective, ViewKind::Top, ViewKind::Front, ViewKind::Side};
    OrthoView m_ortho[4];
    int m_activeSlot = 0;   // где сейчас работают гизмо и хоткеи
    // Слот, ЗАХВАТИВШИЙ мышь на время перетаскивания (-1 — никто).
    //
    // В раскладке из четырёх видов всё вело себя по наведению: панорама,
    // масштаб и гизмо слушались того вида, над которым курсор СЕЙЧАС. Стоило,
    // ведя мышь с зажатой кнопкой, пересечь границу — и вид сверху продолжал
    // тянуть уже другой вид, а объект прыгал. Мышь принадлежит тому виду, в
    // котором нажали, и до отпускания кнопки не переходит никуда.
    int m_dragSlot = -1;

    // Экранный прямоугольник виджета, снятый в КОНЦЕ прошлого кадра. Нужен до
    // того, как виджет нарисован: мышь над ним не должна ни выбирать объект, ни
    // хватать гизмо, а ImGuizmo про окна ImGui ничего не знает и считает
    // попадание по голым координатам.
    bool m_snapFieldShown = false;   // поле шагов привязки нарисовано в этом кадре
    bool m_colliderButtonEnabled = false;   // кнопка правки коллайдера доступна в этом кадре
    ImVec2 m_snapAnchor{0.0f, 0.0f}; // где открывать окно шагов (под полем)
    sage::editor::vptools::OverlayPrefs m_overlay;
    bool m_overlayLoaded = false;
    sage::editor::vptools::Box m_infoRect[4];
    std::vector<std::string> m_infoLines[4];
    ImVec2 m_toolsMin{0.0f, 0.0f};
    ImVec2 m_toolsMax{0.0f, 0.0f};
    bool m_toolsHovered = false;
    // То же самое для карточки превью камеры: она тоже лежит НА сцене, и клик
    // по ней не должен выбирать объект, оказавшийся под ней.
    ImVec2 m_previewMin{0.0f, 0.0f};
    ImVec2 m_previewMax{0.0f, 0.0f};

    // Карточка превью: угол (0 — ЛВ, 1 — ПВ, 2 — ЛН, 3 — ПН) и её перетаскивание.
    int m_previewCorner = 3;
    bool m_previewCornerLoaded = false;
    bool m_previewDragging = false;
    ImVec2 m_previewDragPos{0.0f, 0.0f};

    // Управляемая камера (-1 — никакая) и вид редактора, в который надо вернуть
    // человека при выходе.
    int m_pilotId = -1;
    glm::vec3 m_pilotReturnPos{0.0f};
    float m_pilotReturnYaw = 0.0f, m_pilotReturnPitch = 0.0f, m_pilotReturnFov = 60.0f;

    bool m_cameraDriving = false;  // ПКМ-полёт активен (перехватывает WASD у хоткеев гизмо)
    // Куда вернуть курсор после захвата (см. ViewportPanel.cpp).
    ImVec2 m_captureReturnPos{0.0f, 0.0f};
    bool m_gizmoWasUsing = false; // фронт «начали таскать гизмо» -> одна запись undo
public:
    // Гизмо объекта (ViewportPanel_Gizmo.cpp): матрица гизмо — в опоре
    // объекта; ApplyGizmo переносит сдвиг гизмо в Transform (или в опору).
    static glm::mat4 GizmoFrame(const glm::mat4& objectWorld, const Transform& tr);
    void ApplyGizmo(EditorHost& host, GameObject selected, const glm::mat4& gizmo, bool pivotEdit);
private:
    // Ручки формы коллайдера (режим C) и «мышь занята ими» в этом кадре —
    // тогда щелчок не выбирает объект под ручкой.
    sage::editor::ColliderHandles m_colliderHandles;
    sage::editor::LightHandles m_lightHandles;
public:
    const sage::editor::ColliderHandles& ColliderHandlesState() const { return m_colliderHandles; }
private:
    bool m_colliderMouse = false;
    int m_focusFrames = 3;        // >0 — просим фокус (стартовые кадры + после RequestFocus)

    // Мультивыделение: на старте перетаскивания гизмо запоминаем мировые матрицы
    // ВСЕХ выбранных (и первичной). Каждый кадр применяем накопленную дельту
    // первичной ко всем остальным (стабильно, без дрейфа).
    glm::mat4 m_dragStartPrimary{1.0f};
    std::vector<std::pair<int, glm::mat4>> m_dragStartWorlds;
};
