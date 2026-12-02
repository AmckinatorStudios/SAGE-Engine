#include "TestFramework.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

#include <imgui.h>

#include "EditorTheme.h"
#include "panels/settings/SettingsUi.h"
#include "sage/core/Config.h"
#include "sage/render/SkyDraw.h"
#include "sage/scene/Light.h"

namespace {

struct ImGuiScope {
    ImGuiContext* Ctx = ImGui::CreateContext();
    ImGuiScope() {
        ImGui::GetIO().IniFilename = nullptr;
        EditorTheme::Init();
    }
    ~ImGuiScope() { ImGui::DestroyContext(Ctx); }
};

} // namespace

TEST(editor_uses_native_imgui_dark_palette) {
    ImGuiScope scope;
    ImGuiStyle native;
    ImGui::StyleColorsDark(&native);
    for (int i = 0; i < ImGuiCol_COUNT; ++i) {
        const ImVec4 actual = ImGui::GetStyle().Colors[i];
        const ImVec4 expected = native.Colors[i];
        CHECK_NEAR(actual.x, expected.x, 1e-6f);
        CHECK_NEAR(actual.y, expected.y, 1e-6f);
        CHECK_NEAR(actual.z, expected.z, 1e-6f);
        CHECK_NEAR(actual.w, expected.w, 1e-6f);
    }
    CHECK_NEAR(ImGui::GetStyle().CheckboxScale, 1.0f, 1e-6f);
}

TEST(editor_style_scaling_does_not_accumulate) {
    ImGuiScope scope;
    const float previousScale = EditorTheme::UiScale();
    ImGuiStyle native;
    EditorTheme::SetUiScale(1.25f);
    EditorTheme::Apply();
    EditorTheme::Apply();
    const float scale = EditorTheme::EffectiveScale();
    CHECK_NEAR(ImGui::GetStyle().FramePadding.x, native.FramePadding.x * scale, 1e-6f);
    CHECK_NEAR(ImGui::GetStyle().WindowPadding.y, native.WindowPadding.y * scale, 1e-6f);
    CHECK_NEAR(ImGui::GetStyle().FontScaleMain, scale, 1e-6f);
    EditorTheme::SetUiScale(previousScale);
}

TEST(quality_flags_turn_off_fog_and_sky_but_keep_sky_light) {
    sage::EngineConfig cfg;
    LightingEnvironment env;
    env.Fog.Enabled = true;
    env.Skybox.Enabled = true;
    glm::vec3 skyBefore, groundBefore;
    env.ResolveAmbient(skyBefore, groundBefore);

    sage::render::ApplyQualityToEnvironment(cfg, env);   // всё включено — ничего не трогает
    CHECK_TRUE(env.Fog.Enabled && env.Skybox.Enabled);

    cfg.Fog = false;
    cfg.Skybox = false;
    sage::render::ApplyQualityToEnvironment(cfg, env);
    CHECK_FALSE(env.Fog.Enabled);
    CHECK_FALSE(env.Skybox.Enabled);
    // Небо не рисуется, но светит как прежде: «пресет полегче — мир погас»
    // было бы поломкой, а не оптимизацией.
    glm::vec3 sky, ground;
    env.ResolveAmbient(sky, ground);
    CHECK_NEAR(sky.x, skyBefore.x, 1e-4f);
    CHECK_NEAR(ground.y, groundBefore.y, 1e-4f);
}
