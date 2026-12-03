#pragma once
#include "imgui.h"
#include "../EditorTheme.h"

namespace sage::editor::inspectorlayout {

// Component headers share one left edge. Fields begin just inside their text
// column; restore the cursor on every exit, including early returns.
class ComponentFields {
public:
    ComponentFields() {
        const auto& metrics = EditorTheme::KitMetrics();
        m_indent = metrics.HeaderPadX + metrics.IconSize + metrics.IconGap +
                   ImGui::GetStyle().ItemInnerSpacing.x;
        ImGui::Indent(m_indent);
    }
    ~ComponentFields() { ImGui::Unindent(m_indent); }
    ComponentFields(const ComponentFields&) = delete;
    ComponentFields& operator=(const ComponentFields&) = delete;
private:
    float m_indent = 0.0f;
};

} // namespace sage::editor::inspectorlayout
