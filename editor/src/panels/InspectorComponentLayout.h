#pragma once
#include <cmath>
#include "imgui.h"
#include "../EditorTheme.h"

namespace sage::editor::inspectorlayout {

// Component headers share one left edge. Fields begin just inside their text
// column; restore the cursor on every exit, including early returns.
class ComponentFields {
public:
    ComponentFields() {
        const auto& metrics = EditorTheme::KitMetrics();
        m_indent = ImGui::GetStyle().ItemInnerSpacing.x * 3.0f +
                   std::floor(ImGui::GetFrameHeight() * metrics.ChevronIcon);
        m_start = ImGui::GetCursorScreenPos();
        ImGui::Indent(m_indent);
    }
    ~ComponentFields() {
        ImGui::Unindent(m_indent);
        const float bottom = ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y;
        const auto& metrics = EditorTheme::KitMetrics();
        if (bottom > m_start.y) {
            const float x = m_start.x + std::floor(m_indent * 0.5f);
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x, m_start.y),
                ImVec2(x + metrics.SeparatorThickness, bottom),
                EditorTheme::Color32(EditorTheme::Role::Line));
        }
    }
    ComponentFields(const ComponentFields&) = delete;
    ComponentFields& operator=(const ComponentFields&) = delete;
private:
    float m_indent = 0.0f;
    ImVec2 m_start;
};

} // namespace sage::editor::inspectorlayout
