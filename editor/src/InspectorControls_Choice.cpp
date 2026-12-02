// Standard ImGui widgets with editor labels, icons and stable group IDs.
#include "InspectorControls.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "imgui.h"
#include "EditorIcons.h"

namespace sage::editor::ictl {
namespace {
std::string Visible(const char* text) {
    if (!text) return {};
    const char* end = text + std::strlen(text);
    if (const char* hash = std::strstr(text, "##")) end = hash;
    return std::string(text, end);
}

std::string ButtonText(const GroupItem& item, ButtonLook look) {
    std::string label = item.Icon ? EditorIcons::GlyphUtf8(item.Icon) : std::string();
    const std::string text = look == ButtonLook::IconOnly ? std::string() : Visible(item.Text);
    if (!label.empty() && !text.empty()) label += " ";
    return label + text;
}
} // namespace

bool BeginDropdown(const char* id, const char* preview, DropLook look) {
    if (!preview) preview = "";
    if (!Visible(id).empty()) Label(id);
    if (look == DropLook::Compact)
        ImGui::SetNextItemWidth(ImGui::CalcTextSize(preview).x +
                                ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetFrameHeight());
    std::string label = id;
    if (label.find("##") == std::string::npos) label = "##" + label;
    return ImGui::BeginCombo(label.c_str(), preview);
}

void EndDropdown() { ImGui::EndCombo(); }

bool DropButton(const char* id, const char* preview, bool open, const char* tooltip) {
    ImGui::PushID(id);
    const std::string label = std::string(preview ? preview : "") + "###value";
    if (open) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool clicked = ImGui::Button(label.c_str(), ImVec2(std::max(1.0f, ImGui::CalcItemWidth()), 0));
    if (open) ImGui::PopStyleColor();
    if (!open && tooltip && *tooltip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
    ImGui::PopID();
    return clicked;
}

bool Dropdown(const char* label, int* current, const char* const* items, int count, DropLook look) {
    ImGui::PushID(label);
    Label(label);
    const bool changed = Combo("##dd", current, items, count, look);
    ImGui::PopID();
    return changed;
}

bool Combo(const char* id, int* current, const char* const* items, int count, DropLook look) {
    const char* preview = (*current >= 0 && *current < count) ? items[*current] : "";
    bool changed = false;
    if (BeginDropdown(id, preview, look)) {
        for (int i = 0; i < count; ++i) {
            const bool selected = i == *current;
            ImGui::PushID(i);
            if (ImGui::Selectable(items[i], selected) && !selected) {
                *current = i;
                changed = true;
            }
            ImGui::PopID();
            if (selected) ImGui::SetItemDefaultFocus();
        }
        EndDropdown();
    }
    return changed;
}

int ButtonGroup(const char* id, const GroupItem* items, int count, ButtonLook look, int columns, float width) {
    if (count <= 0) return -1;
    ImGui::PushID(id);
    const float h = ImGui::GetFrameHeight();
    const int cols = columns > 0 ? std::min(columns, count) : count;
    std::vector<std::string> labels;
    float segment = h;
    for (int i = 0; i < count; ++i) {
        labels.push_back(ButtonText(items[i], look));
        if (look != ButtonLook::IconOnly)
            segment = std::max(segment, ImGui::CalcTextSize(labels.back().c_str()).x +
                                       ImGui::GetStyle().FramePadding.x * 2.0f);
    }
    // Keep group geometry compatible with toolbar wrapping and anchor grids.
    // Native buttons draw their own frame, hover and keyboard focus.
    if (width <= 0.0f) {
        width = segment * (float)cols;
        if (look != ButtonLook::IconOnly) width = std::min(width, ImGui::GetContentRegionAvail().x);
    }
    segment = std::max(1.0f, std::floor(width / (float)cols));
    int clicked = -1;
    ImGui::BeginGroup();
    for (int i = 0; i < count; ++i) {
        if (i % cols != 0) ImGui::SameLine(0.0f, 0.0f);
        ImGui::PushID(i);
        ImGui::BeginDisabled(!items[i].Enabled);
        if (items[i].Active)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        const std::string label = labels[i] + "###button";
        if (ImGui::Button(label.c_str(), ImVec2(segment, h))) clicked = i;
        if (items[i].Active) ImGui::PopStyleColor();
        if (items[i].Tooltip && *items[i].Tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", items[i].Tooltip);
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::EndGroup();
    ImGui::PopID();
    return clicked;
}

bool Button(const char* icon, const char* text, const char* tooltip, ButtonLook look, float width, bool active) {
    GroupItem it;
    it.Icon = icon;
    it.Text = text;
    it.Tooltip = tooltip;
    it.Active = active;
    // ID — по подписи целиком (с «##»), иначе по значку.
    return ButtonGroup(text && *text ? text : (icon ? icon : "##btn"), &it, 1, look, 0, width) == 0;
}

} // namespace sage::editor::ictl
