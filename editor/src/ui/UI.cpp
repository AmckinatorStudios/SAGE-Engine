#include "ui/UI.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

#include "imgui_internal.h"

#include "EditorIcons.h"
#include "InspectorControls.h"

namespace Sage::UI {

using EditorTheme::Role;

namespace {

// Цвет по роли — короткий псевдоним, чтобы код компонентов читался.
ImVec4 C(Role r) { return EditorTheme::Color(r); }

// Ширина колонки подписей в сетке свойств. Не константа: узкий инспектор
// обязан отдавать значению больше места, чем подписи (см. BeginProperties).
float& LabelWidthRef() {
    static float w = 0.0f;
    return w;
}

} // namespace

bool Button(const char* label, ButtonStyle style, const ImVec2& size) {
    // Keep call sites compatible while retiring per-action button skins.
    (void)style;
    return ImGui::Button(label, size);
}

bool IconButton(const char* icon, const char* tooltip, bool active, const char* shortcut) {
    const bool pressed = sage::editor::ictl::Button(icon, nullptr, nullptr,
                                                   sage::editor::ictl::ButtonLook::IconOnly, 0.0f, active);
    if (tooltip) Tooltip(tooltip, shortcut);
    return pressed;
}

bool SearchField(const char* id, char* buf, size_t bufSize, const char* hint, float width) {
    const Style& ui = Get();
    ImGui::PushID(id);
    if (width > 0.0f) ImGui::SetNextItemWidth(width);
    else ImGui::SetNextItemWidth(-FLT_MIN);

    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float iconRoom = ui.IconSize + ui.SpacingSM;
    // Место под иконку — отступом самого поля, а не Dummy рядом: иначе иконка
    // и рамка живут отдельно и разъезжаются при любой смене размера.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(ui.PaddingControl + iconRoom, ui.PaddingControlY));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, C(Role::Input));
    const bool changed = ImGui::InputTextWithHint("##field", hint, buf, bufSize);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    const float h = ImGui::GetItemRectSize().y;
    EditorIcons::Overlay(start.x + ui.PaddingControl, start.y + (h - ui.IconSize) * 0.5f,
                         ui.IconSize, "search",
                         glm::vec3(C(Role::TextFaint).x, C(Role::TextFaint).y, C(Role::TextFaint).z));
    ImGui::PopID();
    return changed;
}

bool Section(const char* label, bool defaultOpen) {
    const Style& ui = Get();
    ImGui::PushStyleColor(ImGuiCol_Header, C(Role::SurfaceAlt));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, C(Role::Elevated));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, C(Role::Elevated));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui.PaddingControl, ui.PaddingControlY));
    const bool open = ImGui::CollapsingHeader(
        label, defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : 0);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    return open;
}

void PanelHeader(const char* title) {
    const Style& ui = Get();
    ImGui::PushStyleColor(ImGuiCol_Text, C(Role::Text));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::Dummy(ImVec2(ui.SpacingSM, ui.HeaderHeight - ImGui::GetTextLineHeight()));
}

void Separator() {
    const Style& ui = Get();
    ImGui::Dummy(ImVec2(0.0f, ui.SpacingXS));
    ImGui::PushStyleColor(ImGuiCol_Separator, C(Role::Line));
    ImGui::Separator();
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0.0f, ui.SpacingXS));
}

namespace {
// Открылась ли таблица свойств. BeginTable возвращает false, когда окно не
// рисуется (свёрнуто, за соседней вкладкой, нулевой ширины), и тогда
// TableNextRow в PropertyLabel обращался к несуществующей таблице — редактор
// падал (SIGSEGV в ImGui::TableNextRow). Стек — таблицы свойств вкладываются.
std::vector<bool>& OpenTables() {
    static std::vector<bool> s;
    return s;
}
} // namespace

void BeginProperties(const char* id) {
    const Style& ui = Get();
    // Колонка подписей адаптивная: на широкой панели она фиксирована (значения
    // начинаются на одной координате), на узкой ужимается до 40 % ширины —
    // иначе полю остаётся полтора сантиметра и в нём не видно числа.
    const float avail = ImGui::GetContentRegionAvail().x;
    LabelWidthRef() = ImMin(ui.LabelColumn, avail * 0.42f);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0.0f, ui.SpacingXS));
    const bool open = ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit);
    OpenTables().push_back(open);
    if (!open) return;
    ImGui::TableSetupColumn("l", ImGuiTableColumnFlags_WidthFixed, LabelWidthRef());
    ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
}

void EndProperties() {
    const bool open = !OpenTables().empty() && OpenTables().back();
    if (!OpenTables().empty()) OpenTables().pop_back();
    if (open) ImGui::EndTable();
    ImGui::PopStyleVar();
}

void PropertyLabel(const char* label, const char* tooltip) {
    // Таблица не открылась — окно сейчас не рисуется; поля за подписью ImGui
    // и так пропустит, а строку таблицы заводить не во что.
    if (OpenTables().empty() || !OpenTables().back()) return;
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, C(Role::TextDim));
    // Длинная подпись УКОРАЧИВАЕТСЯ, а не расталкивает колонку: сетка держится
    // на том, что значения начинаются в одной координате всегда.
    const std::string shown = Truncate(label, LabelWidthRef() - Get().SpacingSM);
    ImGui::TextUnformatted(shown.c_str());
    ImGui::PopStyleColor();
    if (shown != label || tooltip) Tooltip(tooltip ? tooltip : label);
    ImGui::TableSetColumnIndex(1);
}

bool PropertyVec3(const char* id, float v[3], float speed, const char* format,
                  float reserveRight) {
    const Style& ui = Get();
    ImGui::PushID(id);
    const float avail = ImMax(ImGui::GetContentRegionAvail().x - reserveRight, 60.0f);
    const float gap = ui.SpacingXS;
    static const char* kAxis[3] = {"X", "Y", "Z"};

    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(ui.PaddingControlY, ui.PaddingControlY));
    const float frameH = ImGui::GetFrameHeight();
    // Буква оси — ОТДЕЛЬНЫЙ ярлык ПЕРЕД полем, а не наложение поверх него.
    // Раньше буква рисовалась поверх той же прямоугольной области, что и
    // само число, а ImGui центрирует число по ВСЕЙ ширине поля — «-1.600»
    // шире, чем «0.0», и рано или поздно наезжает на букву: жаловались
    // именно на это («вплотную»). У ярлыка и у поля значения теперь СВОИ,
    // непересекающиеся прямоугольники — наехать друг на друга им нечем.
    // Плашка — ВПРИТЫК к букве (по бокам чуть-чуть, не треть поля): раньше
    // отступ считался от SpacingSM (8 — зазор между СОСЕДНИМИ полями строки),
    // а тут не зазор, а рамка вокруг одной буквы, и она забирала себе больше
    // трети каждого поля — с тем и жаловались, что поля стали узкими и
    // мелкими. Цифрам достаётся весь освободившийся остаток.
    const float labelW = ImGui::CalcTextSize("X").x + ui.SpacingXS * 1.5f;
    const float labelGap = ui.SpacingXS * 0.5f;
    const float groupW = ImFloor((avail - gap * 2.0f) / 3.0f);

    bool changed = false;
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine(0.0f, gap);
        ImGui::PushID(i);

        // Плашка — ПОЧТИ СПЛОШНОЙ цвет оси и БЕЛАЯ буква, а не приглушённая
        // тонировка: полупрозрачная подложка прошлой версии («плохо видно»)
        // сливалась и с тёмной, и со светлой темой. Сплошной цвет читается
        // в обеих без исключений — ровно как сам манипулятор сцены, который
        // тоже красят чистым, а не приглушённым (см. EditorTheme::AxisColor).
        const ImVec4 axis = EditorTheme::AxisColor(i);
        const ImU32 axisBg = ImGui::GetColorU32(ImVec4(axis.x, axis.y, axis.z, 0.92f));
        const ImU32 axisFg = IM_COL32(255, 255, 255, 255);
        const ImVec2 labelP0 = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(labelW, frameH));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(labelP0, ImVec2(labelP0.x + labelW, labelP0.y + frameH),
                          axisBg, ui.CornerRadiusSmall);
        const ImVec2 letterSize = ImGui::CalcTextSize(kAxis[i]);
        dl->AddText(ImVec2(labelP0.x + (labelW - letterSize.x) * 0.5f,
                           labelP0.y + (frameH - letterSize.y) * 0.5f),
                    axisFg, kAxis[i]);
        ImGui::SameLine(0.0f, labelGap);

        // Та же поправка на остаток от округления, что была у ширины поля
        // целиком: без неё третья группа (ярлык+поле) на паре пикселей не
        // дотягивалась бы до правого края панели.
        const float thisGroupW = (i == 2) ? ImMax(groupW, avail - (groupW + gap) * 2.0f) : groupW;
        const float fieldW = ImMax(thisGroupW - labelW - labelGap, 24.0f);
        ImGui::SetNextItemWidth(fieldW);
        changed |= ImGui::DragFloat("##v", &v[i], speed, 0.0f, 0.0f, format);
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    return changed;
}

void Badge(const char* text, Role role) {
    const Style& ui = Get();
    const ImVec4 col = C(role);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(col.x, col.y, col.z, 0.16f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(col.x, col.y, col.z, 0.16f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(col.x, col.y, col.z, 0.16f));
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    // Два пикселя по вертикали: без них буквы касались краёв подложки, и
    // бейдж выглядел обрезанным снизу.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui.SpacingSM, 2.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ui.CornerRadiusSmall);
    ImGui::Button(text);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
}

void TextSecondary(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    ImGui::PushStyleColor(ImGuiCol_Text, C(Role::TextDim));
    ImGui::TextV(fmt, args);
    ImGui::PopStyleColor();
    va_end(args);
}

void EmptyState(const char* title, const char* hint) {
    const Style& ui = Get();
    // Пустая панель без объяснения читается как поломка. Текст ставится по
    // центру доступного места, а не в угол: угол выглядит как забытая надпись.
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float titleW = ImGui::CalcTextSize(title).x;
    ImGui::Dummy(ImVec2(0.0f, ImMax(avail.y * 0.3f, ui.SpacingXL)));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImMax((avail.x - titleW) * 0.5f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, C(Role::TextDim));
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    if (hint && *hint) {
        ImGui::Dummy(ImVec2(0.0f, ui.SpacingXS));
        const float hintW = ImMin(ImGui::CalcTextSize(hint).x, avail.x - ui.SpacingLG * 2.0f);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImMax((avail.x - hintW) * 0.5f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, C(Role::TextFaint));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + hintW);
        ImGui::TextUnformatted(hint);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
}

void Tooltip(const char* text, const char* shortcut) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    const Style& ui = Get();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui.SpacingSM, ui.SpacingXS));
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(text);
    if (shortcut && *shortcut) {
        ImGui::PushStyleColor(ImGuiCol_Text, C(Role::TextFaint));
        ImGui::TextUnformatted(shortcut);
        ImGui::PopStyleColor();
    }
    ImGui::EndTooltip();
    ImGui::PopStyleVar();
}

std::string Truncate(const char* text, float maxWidth) {
    if (!text || !*text) return {};
    if (maxWidth <= 0.0f) return text;
    if (ImGui::CalcTextSize(text).x <= maxWidth) return text;

    const char* kEllipsis = "...";
    const float dots = ImGui::CalcTextSize(kEllipsis).x;
    std::string out;
    // По ОДНОМУ СИМВОЛУ UTF-8, а не по байту: обрезав кириллицу посередине
    // буквы, получим не «короче», а мусор в конце строки.
    const char* p = text;
    while (*p) {
        const char* next = p + 1;
        while ((*next & 0xC0) == 0x80) ++next;   // хвостовые байты символа
        std::string probe = out + std::string(p, next);
        if (ImGui::CalcTextSize(probe.c_str()).x + dots > maxWidth) break;
        out = std::move(probe);
        p = next;
    }
    if (out.empty()) return kEllipsis;
    return out + kEllipsis;
}

// --- всплывающие окна и меню ----------------------------------------------

MenuScope::MenuScope() {
    // Значения берутся У ТЕМЫ, а не у текущего стиля: текущий и есть то, что
    // могло быть обнулено вокруг (см. комментарий в UI.h).
    const EditorTheme::Metrics& m = EditorTheme::Current().Metric;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, m.WindowPadding);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, m.FramePadding);
    // Пункты меню — ряд строк, и по вертикали им нужно чуть больше воздуха, чем
    // элементам в плотной панели: ряд из пятнадцати строк без просветов
    // читается как сплошное полотно, в котором глазу не за что зацепиться.
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                        ImVec2(m.ItemSpacing.x, ImMax(m.ItemSpacing.y, 6.0f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, m.ItemInnerSpacing);
}

MenuScope::~MenuScope() { ImGui::PopStyleVar(4); }

void MenuSection(const char* label, bool first) {
    // Воздух даёт сам ItemSpacing меню. Пустышки сверху и снизу добавляли к
    // нему ещё по отступу на КАЖДОЙ стороне линии и заголовка — между
    // группами выходило по сорок точек пустоты, и меню из пятнадцати
    // пунктов не влезало в окно.
    if (!first) ImGui::Separator();
    TextSecondary("%s", label);
}

} // namespace Sage::UI
