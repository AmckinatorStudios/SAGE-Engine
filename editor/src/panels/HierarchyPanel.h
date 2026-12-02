#pragma once
#include <string>
#include "../HierarchyRows.h"
#include "imgui.h"

#include <vector>

#include <entt/entt.hpp>

#include "../RectSelect.h"

class EditorHost;
class Scene;

// Панель Hierarchy — ДЕРЕВО сущностей сцены с иерархией родитель/ребёнок:
// выбор, создание (ПКМ по пустому месту), Create Child / Duplicate / Unparent /
// Delete (ПКМ по сущности), перетаскивание одной сущности на другую для смены
// родителя (drag-drop) и перетаскивание в пустую зону — открепление в корень.
// Раскрытые строки кэшируются до изменения структуры сцены или раскрытия узла.
class HierarchyPanel {
public:
    void Draw(EditorHost& host, bool* open, const std::string& windowId = "Hierarchy");

    // Какой значок у сущности в списке. Публично — потому что это ДОГОВОР с
    // человеком, а не подробность рисования: значок отвечает на вопрос «что это
    // за предмет», и правило «все формы — один значок, а типы света разные»
    // проверяется, а не держится на памяти того, кто последним правил список.
    static const char* IconFor(entt::registry& reg, entt::entity e);

private:
    sage::editor::HierarchyRows m_rows;
    int m_pinnedId = -1; // активная строка/drag-source/меню остаётся поданной ImGui
    void DrawNode(EditorHost& host, Scene& scene, const sage::editor::HierarchyRows::Row& row);
    void DrawConnections(int index, const ImVec2& origin, float rowHeight);

    sage::editor::rectselect::State m_rect;
    // Кого рамка задела в ЭТОМ кадре. Собирается по ходу рисования дерева:
    // прямоугольник строки известен только сразу после её отрисовки.
    std::vector<int> m_rectHits;
    bool m_rectActive = false;

    // ВЫБОР ДИАПАЗОНА С SHIFT: якорь и порядок строк НА ЭКРАНЕ.
    //
    // Порядок — тот, который человек видит: дерево, обойдённое сверху вниз, со
    // свёрнутыми ветками (их детей на экране нет, и в диапазон они не входят).
    // Полный порядок для Shift/drag-drop лежит в m_rows; здесь только реально
    // поданные строки и координаты для самопроверки.
    std::vector<int> m_visibleRows;
    int m_pendingPick = -1;   // щелчок по выделенному в группе: решится на отпускании
    std::vector<ImVec2> m_rowCenters;   // где эти строки на экране (для самопроверки)
    int m_anchorId = -1;
    int m_shiftClickId = -1;

public:
    // Сколько строк нарисовано в этом кадре и где их середина. Нужно
    // самопроверке: она выбирает диапазон настоящими щелчками с Shift.
    int RowCount() const { return (int)m_rowCenters.size(); }
    ImVec2 RowCenter(int i) const { return m_rowCenters[(size_t)i]; }
    int RowId(int i) const { return m_visibleRows[(size_t)i]; }
};
