#include "EditorTheme.h"

#include <string>

#include "ImGuizmo.h"
#include "Localization.h"
#include "EditorIcons.h"

#include <algorithm>
#include <cmath>
#include <cstdio>


#include "EditorPrefs.h"
#include "InspectorControls.h"
#include "ui/UIStyle.h"


namespace EditorTheme {

namespace {

// Совместимость цветовых ролей панелей со стандартной палитрой ImGui.
Theme NativeTheme() {
    Theme t;
    t.Id = "imgui-dark";
    t.Name = "ImGui Dark";
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    for (int i = 0; i < (int)Role::_Count; ++i) t.Colors[i] = style.Colors[ImGuiCol_Text];
    auto set = [&](Role r, ImGuiCol c) { t.Colors[(int)r] = style.Colors[c]; };
    set(Role::Bg, ImGuiCol_WindowBg);
    set(Role::Surface, ImGuiCol_WindowBg);
    set(Role::SurfaceAlt, ImGuiCol_ChildBg);
    set(Role::Elevated, ImGuiCol_PopupBg);
    set(Role::Input, ImGuiCol_FrameBg);
    set(Role::Overlay, ImGuiCol_PopupBg);
    set(Role::Line, ImGuiCol_Border);
    set(Role::LineStrong, ImGuiCol_Border);
    set(Role::TextDim, ImGuiCol_TextDisabled);
    set(Role::TextFaint, ImGuiCol_TextDisabled);
    set(Role::TextOnAccent, ImGuiCol_Text);
    set(Role::Accent, ImGuiCol_CheckMark);
    set(Role::AccentHover, ImGuiCol_ButtonHovered);
    set(Role::AccentActive, ImGuiCol_ButtonActive);
    set(Role::AccentMuted, ImGuiCol_Header);
    set(Role::Hover, ImGuiCol_HeaderHovered);
    set(Role::Selection, ImGuiCol_Header);
    return t;
}

float& ScaleRef() {
    static float scale = 1.0f;
    return scale;
}

} // namespace

const Theme& Current() {
    static const Theme theme = NativeTheme();
    return theme;
}

float UiScale() { return ScaleRef(); }

namespace {
float& SystemScaleRef() {
    static float s = 1.0f;
    return s;
}
} // namespace

float SystemScale() { return SystemScaleRef(); }

void SetSystemScale(float scale) {
    // 100…300%: за пределами — ответ монитора, которому верить нельзя.
    const float s = std::clamp(scale > 0.01f ? scale : 1.0f, 1.0f, 3.0f);
    if (std::abs(s - SystemScaleRef()) < 0.01f) return;
    SystemScaleRef() = s;
    if (ImGui::GetCurrentContext()) Apply();
}

float EffectiveScale() { return std::clamp(ScaleRef() * SystemScaleRef(), 0.5f, 4.0f); }

void SetUiScale(float scale) {
    ScaleRef() = std::clamp(scale, 0.75f, 2.0f);
    sage::editor::prefs::SetFloat("uiScale", ScaleRef());
    Apply();
}

ImVec4 Color(Role role) { return Current().Colors[(int)role]; }
ImU32 Color32(Role role) { return ImGui::ColorConvertFloat4ToU32(Color(role)); }

ImVec4 ColorAlpha(Role role, float alpha) {
    ImVec4 c = Color(role);
    c.w *= alpha;
    return c;
}

ImU32 Color32Alpha(Role role, float alpha) {
    return ImGui::ColorConvertFloat4ToU32(ColorAlpha(role, alpha));
}

void Init() {
    ScaleRef() = std::clamp(sage::editor::prefs::GetFloat("uiScale", 1.0f), 0.75f, 2.0f);
    Apply();
}

void LoadFont() {
    ImGuiIO& io = ImGui::GetIO();
    const char* candidates[] = {
        "assets/fonts/editor.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
    };
    for (const char* path : candidates) {
        FILE* probe = std::fopen(path, "rb");
        if (!probe) continue;
        std::fclose(probe);
        io.Fonts->AddFontFromFileTTF(path, 16.0f, nullptr, io.Fonts->GetGlyphRangesCyrillic());
        EditorIcons::LoadFont();
        return;
    }
    // Ничего не нашлось — остаёмся на встроенном ProggyClean (ASCII). Иконки при
    // этом обязаны быть: они свои, встроенные, и от системных шрифтов не зависят.
    EditorIcons::LoadFont();
}

// ЦВЕТА МАНИПУЛЯТОРА — ЧИСТЫЕ И ОДНИ И ТЕ ЖЕ ВЕЗДЕ.
//
// По умолчанию ImGuizmo красит оси в половинную яркость (0.666 от чистого), и
// на кадре сцены это выглядит бурым, болотным и тёмно-синим: три почти
// одинаковых тёмных штриха, в которых красную ось от синей отличаешь не сразу,
// а на тёмном полу — вообще никак. Гизмо существует ради мгновенного ответа
// «какая это ось», и вся его работа держится на цвете.
//
// Те же три цвета, что у гизмо осей в углу (ViewGizmo.cpp) и у осей объекта в
// сцене (DebugDraw::Axes): «красное — X» человек запоминает один раз.
namespace {
Kit& KitRef() {
    static Kit k;
    return k;
}
} // namespace

const Kit& KitMetrics() { return KitRef(); }

Kit ScaledKit(float k, float radiusFrame, float separatorSize, float fontSize) {
    // Пиксели — под масштаб интерфейса; доли высоты поля — как есть.
    Kit kit;
    for (float* f : {&kit.LabelMin, &kit.LabelMax, &kit.LabelGap, &kit.TagGap, &kit.PairGap, &kit.AxisGap, &kit.Indent,
                     &kit.GroupGap, &kit.SectionGap, &kit.FieldMin, &kit.SegmentMin, &kit.NumberMin, &kit.NumberMax,
                     &kit.SeparatorInset, &kit.TagPad, &kit.TagInset, &kit.HeaderExtra,
                     &kit.HeaderPadX, &kit.ButtonPadX, &kit.ButtonPadXCompact, &kit.IconGap, &kit.ToolbarPadX, &kit.ToolbarPadY,
                     &kit.ToolGap})
        *f = std::floor(*f * k);
    kit.Rounding = radiusFrame;
    kit.SeparatorThickness = std::max(1.0f, std::floor(separatorSize * k));
    kit.IconSize = std::floor(fontSize * k);
    return kit;
}

ImU32 ControlFill(State s) {
    switch (s) {
        case State::Hover: return ImGui::GetColorU32(ImGuiCol_FrameBgHovered);
        case State::Focused:
        case State::Active: return ImGui::GetColorU32(ImGuiCol_FrameBgActive);
        case State::Disabled: return ImGui::GetColorU32(ImGuiCol_FrameBg, 0.5f);
        default: return ImGui::GetColorU32(ImGuiCol_FrameBg);
    }
}

ImU32 SegmentFill(State s) {
    switch (s) {
        case State::Hover: return Color32(Role::Hover);
        case State::Active: return Color32(Role::AccentMuted);
        case State::Focused: return Color32Alpha(Role::Accent, 0.12f);
        default: return 0;
    }
}

ImU32 ControlBorder(State s) {
    if (s == State::Focused || s == State::Active) return Color32(Role::Accent);
    // Рамка покоя — только в темах, где поля вообще с рамкой (тот же признак,
    // что у нативных полей ImGui: иначе kit и ImGui-контролы выглядят по-разному).
    if (Current().Metric.BorderFrame <= 0.0f) return 0;
    return Color32(s == State::Hover ? Role::LineStrong : Role::Line);
}

ImVec4 IconTint(State s) {
    switch (s) {
        case State::Hover: return Color(Role::Text);
        case State::Focused:
        case State::Active: return Color(Role::Accent);
        case State::Disabled: return Color(Role::TextFaint);
        default: return Color(Role::TextDim);
    }
}

ImVec4 AxisColor(int axis) {
    static const ImVec4 kAxisColors[3] = {
        ImVec4(1.00f, 0.22f, 0.22f, 1.00f),  // X — красный
        ImVec4(0.25f, 0.90f, 0.25f, 1.00f),  // Y — зелёный
        ImVec4(0.22f, 0.46f, 1.00f, 1.00f),  // Z — синий
    };
    return kAxisColors[axis >= 0 && axis < 3 ? axis : 0];
}

void ApplyGizmoColors() {
    ImGuizmo::Style& st = ImGuizmo::GetStyle();
    st.Colors[ImGuizmo::DIRECTION_X] = AxisColor(0);
    st.Colors[ImGuizmo::DIRECTION_Y] = AxisColor(1);
    st.Colors[ImGuizmo::DIRECTION_Z] = AxisColor(2);
    // Плоскости — те же цвета полупрозрачными: это те же оси, взятые парой.
    st.Colors[ImGuizmo::PLANE_X] = ImVec4(AxisColor(0).x, AxisColor(0).y, AxisColor(0).z, 0.42f);
    st.Colors[ImGuizmo::PLANE_Y] = ImVec4(AxisColor(1).x, AxisColor(1).y, AxisColor(1).z, 0.42f);
    st.Colors[ImGuizmo::PLANE_Z] = ImVec4(AxisColor(2).x, AxisColor(2).y, AxisColor(2).z, 0.42f);
    // Подсветка захваченной ручки — янтарная, как кайма выделения: одно
    // «сейчас работают с этим» на весь редактор.
    st.Colors[ImGuizmo::SELECTION] = ImVec4(1.00f, 0.62f, 0.12f, 0.85f);
    st.Colors[ImGuizmo::ROTATION_USING_BORDER] = ImVec4(1.00f, 0.62f, 0.12f, 1.00f);
    st.Colors[ImGuizmo::ROTATION_USING_FILL] = ImVec4(1.00f, 0.62f, 0.12f, 0.35f);
    // Линии потолще: тройка тонких штрихов по яркой сцене теряется, а попасть
    // по ним мышью надо с первого раза.
    st.TranslationLineThickness = 4.0f;
    st.TranslationLineArrowSize = 8.0f;
    st.RotationLineThickness = 3.0f;
    st.RotationOuterLineThickness = 3.0f;
    st.ScaleLineThickness = 4.0f;
    st.ScaleLineCircleSize = 7.0f;
}

void Apply() {
    const float scale = EffectiveScale();
    Sage::UI::Rebuild(scale);
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle();
    ImGui::StyleColorsDark(&style);
    style.ScaleAllSizes(scale);
    style.FontScaleMain = scale;
    KitRef() = ScaledKit(scale, style.FrameRounding, style.SeparatorSize / scale, 16.0f);
}


void Hint(const char* text) {
    if (!text || !*text) return;
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    ImGui::BeginTooltip();
    // Перенос по ширине: пояснения бывают в две-три строки, а подсказка во всю
    // ширину экрана нечитаема.
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

bool BeginMore(const char* id) {
    // Метка «##id» в самой подписи, а не PushID вокруг: открытый узел кладёт
    // свой идентификатор на стек, и PopID сразу за ним снял бы не тот.
    const std::string label = std::string(T("More settings")) + "##" + id;
    return ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
}

void EndMore() { ImGui::TreePop(); }

namespace {

// ШАПКА РАЗДЕЛА — тот же вид, что у разделов инспектора интерфейса
// (ictl::BeginSection): нейтральная подложка без цветной метки, значок, ЗАГЛАВНЫЕ
// буквы, стрелка; справа — сброс и корзина. Раскрытие хранится там же, где
// его держал CollapsingHeader (хранилище окна по id подписи), — состояние и
// «###id» прежние.
bool HeaderImpl(const char* icon, const char* label, ImGuiTreeNodeFlags flags, bool* removeClicked,
                const char* hint, bool* resetClicked, bool leadingArrow = false) {
    // Шапка — общая шапка Editor UI Kit (та же, что у разделов инспектора
    // интерфейса); здесь — только где помнить раскрытие: в хранилище окна,
    // по подписи раздела.
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID id = ImGui::GetID(label);
    bool open = storage->GetInt(id, (flags & ImGuiTreeNodeFlags_DefaultOpen) ? 1 : 0) != 0;
    sage::editor::ictl::HeaderActions act;
    act.Reset = resetClicked;
    act.Remove = removeClicked;
    act.Hint = hint;
    act.LeadingArrow = leadingArrow;
    if (sage::editor::ictl::SectionHeader(label, icon, label, &open, act)) storage->SetInt(id, open ? 1 : 0);
    return open;
}

} // namespace

bool SectionHeader(const char* icon, const char* label, ImGuiTreeNodeFlags flags,
                   bool* removeClicked, const char* hint, bool* resetClicked) {
    return HeaderImpl(icon, label, flags, removeClicked, hint, resetClicked);
}

bool SectionHeader(const char* label, ImGuiTreeNodeFlags flags, bool* removeClicked,
                   const char* hint, bool* resetClicked) {
    return HeaderImpl(nullptr, label, flags, removeClicked, hint, resetClicked);
}

bool ComponentHeader(const char* icon, const char* label, ImGuiTreeNodeFlags flags,
                     bool* removeClicked, const char* hint, bool* resetClicked) {
    return HeaderImpl(icon, label, flags, removeClicked, hint, resetClicked, true);
}

bool ColoredButton(const char* label, Role role, const ImVec2& size) {
    const ImVec4 base = Color(role);
    // Наведение светлее, нажатие темнее — на любом цвете и в любой теме, без
    // второй и третьей записи в палитре под каждую кнопку.
    auto shade = [](const ImVec4& c, float k) {
        return ImVec4(std::clamp(c.x * k, 0.0f, 1.0f), std::clamp(c.y * k, 0.0f, 1.0f),
                      std::clamp(c.z * k, 0.0f, 1.0f), c.w);
    };
    ImGui::PushStyleColor(ImGuiCol_Button, base);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, shade(base, 1.15f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, shade(base, 0.85f));
    ImGui::PushStyleColor(ImGuiCol_Text, Color(Role::TextOnAccent));
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return clicked;
}

} // namespace EditorTheme
