#pragma once
#include <string>

#include "imgui.h"

#include "EditorTheme.h"
#include "ui/UIStyle.h"

// Editor layout helpers. Buttons use standard ImGui widgets and the current
// ImGui style; these wrappers preserve existing panel call sites.
namespace Sage::UI {

// Compatibility hints retained during migration; Button draws all variants
// using the current ImGui style.
enum class ButtonStyle {
    Primary,    // главное действие экрана. На экране оно ОДНО
    Secondary,  // обычное действие
    Ghost,      // действие «на полях»: без заливки, только текст
    Danger,     // необратимое: удалить, сбросить
    Success,    // подтверждающее: играть, применить
};

bool Button(const char* label, ButtonStyle style = ButtonStyle::Secondary,
            const ImVec2& size = ImVec2(0, 0));

// Кнопка-иконка. tooltip обязателен по сигнатуре, а не «желателен»: кнопка без
// подписи и без подсказки — это ребус, и в редакторе таких быть не должно.
bool IconButton(const char* icon, const char* tooltip, bool active = false,
                const char* shortcut = nullptr);

// --- поля -----------------------------------------------------------------

// Поле поиска: иконка внутри слева, подсказка внутри, крестик очистки справа.
// Одно на весь редактор — в ассетах, иерархии, настройках и палитре команд.
bool SearchField(const char* id, char* buf, size_t bufSize, const char* hint,
                 float width = -1.0f);

// --- разделы и заголовки --------------------------------------------------

// Заголовок раздела инспектора. Возвращает true, если раздел раскрыт.
bool Section(const char* label, bool defaultOpen = true);

// Шапка панели: название слева, произвольные кнопки справа (рисует вызывающий
// между Begin/End). Держит одинаковую высоту во всех панелях.
void PanelHeader(const char* title);

// Тонкий разделитель с отступами по сетке. ImGui::Separator даёт линию впритык
// к соседям, и от этого разделы «слипаются».
void Separator();

// --- сетка свойств --------------------------------------------------------
//
// ГЛАВНОЕ в инспекторе. Подписи стоят в колонке фиксированной ширины, значения
// начинаются на одной координате во всех строках и во всех разделах. Без этого
// инспектор выглядит рваным, сколько ни правь цвета.
//
//     BeginProperties();
//       PropertyLabel("Position"); PropertyVec3("##pos", v);
//       PropertyLabel("Visible");  ImGui::Checkbox("##vis", &b);
//     EndProperties();
void BeginProperties(const char* id = "props");
void EndProperties();
// Подпись + переход в колонку значения. tooltip — пояснение при наведении.
void PropertyLabel(const char* label, const char* tooltip = nullptr);
// Три поля X/Y/Z в одну строку, ровно по ширине колонки значения.
//
// reserveRight — сколько пикселей оставить справа под чужой элемент в той же
// строке (замок связи осей у масштаба). Без него поля занимают всю колонку и
// кнопка, поданная следом, уезжает за край панели.
bool PropertyVec3(const char* id, float v[3], float speed = 0.01f,
                  const char* format = "%.3f", float reserveRight = 0.0f);

// --- всплывающие окна и меню ----------------------------------------------
//
// ОТСТУПЫ ВСПЛЫВАЮЩЕГО ОКНА БЕРУТСЯ В МОМЕНТ BeginPopup — то есть те, что
// протолкнуты вокруг. Это и ломало вид: строка инструментов вьюпорта рисуется с
// обнулённым WindowPadding (кнопки обязаны сложиться в плотный ряд поверх
// сцены, а не висеть в рамке), и меню, открытое из неё, получало ту же ноль —
// пункты прижимались к самому краю окна, без единого отступа. Снаружи это
// читается как «список сломан», и правильно читается.
//
// MenuScope возвращает меню отступы ТЕМЫ, а не «текущие»: текущие — это ровно
// то, что мы чиним. Ставится ПЕРЕД BeginPopup и живёт до конца EndPopup:
// WindowPadding читается при открытии окна, а FramePadding и ItemSpacing — по
// ходу отрисовки пунктов.
//
//     void Panel::DrawMenu() {
//         Sage::UI::MenuScope menu;          // <- до BeginPopup
//         if (!ImGui::BeginPopup("##id")) return;
//         ...
//         ImGui::EndPopup();
//     }
struct MenuScope {
    MenuScope();
    ~MenuScope();
    MenuScope(const MenuScope&) = delete;
    MenuScope& operator=(const MenuScope&) = delete;
};

// Подпись группы пунктов внутри меню: линия, воздух, приглушённый заголовок.
//
// Отдельной функцией, потому что руками это писали тремя вызовами подряд
// (Separator + TextDisabled) и каждый раз с разным воздухом — а группы в одном
// меню обязаны отбиваться одинаково, иначе меню выглядит собранным из кусков.
// first — первая группа в меню: ей линия сверху не нужна, над ней и так край.
void MenuSection(const char* label, bool first = false);

// --- мелочи ---------------------------------------------------------------

// Значок-метка: тип ассета, счётчик, состояние. Компактный, с фоном роли.
void Badge(const char* text, EditorTheme::Role role = EditorTheme::Role::TextDim);

// Текст второго плана (подписи, единицы, пояснения).
void TextSecondary(const char* fmt, ...) IM_FMTARGS(1);
// Пояснение в рамке пустого состояния: заголовок и строка «что сделать».
void EmptyState(const char* title, const char* hint);

// Подсказка при наведении на ПРЕДЫДУЩИЙ элемент. shortcut рисуется второй
// строкой, приглушённо.
void Tooltip(const char* text, const char* shortcut = nullptr);

// Обрезать текст под ширину с многоточием. Возвращает то, что влезло; полное
// значение вызывающий обычно кладёт в Tooltip.
std::string Truncate(const char* text, float maxWidth);

} // namespace Sage::UI
