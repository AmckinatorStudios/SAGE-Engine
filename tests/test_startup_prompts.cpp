#include "TestFramework.h"
#include "../editor/src/StartupPrompts.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <string>

namespace {
struct Prompts {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();
    bool crash = true;
    bool recovery = true;
    int crashFrames = 0;
    int recoveryFrames = 0;

    Prompts() {
        ImGui::SetCurrentContext(context);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(800, 600);
        io.DeltaTime = 1.0f / 60.0f;
        unsigned char* pixels = nullptr;
        int width = 0, height = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    }
    ~Prompts() {
        ImGui::DestroyContext(context);
        ImGui::SetCurrentContext(previous);
    }
    void Draw(const char* id, bool& pending, int& frames, bool dismiss) {
        if (!ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
        if (ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ++frames;
            ImGui::TextUnformatted("Startup information");
            if (dismiss) {
                pending = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    void Frame(bool dismissCrash = false, bool dismissRecovery = false, bool legacy = false) {
        ImGui::NewFrame();
        ImGui::Begin("Host");
        auto drawCrash = [&] { Draw("Crash###crash-report", crash, crashFrames, dismissCrash); };
        auto drawRecovery = [&] { Draw("Recover###Restore scene?", recovery, recoveryFrames, dismissRecovery); };
        if (legacy) {
            if (crash) drawCrash();
            if (recovery) drawRecovery();
        } else {
            sage::editor::DrawStartupPrompts(crash, recovery, drawCrash, drawRecovery);
        }
        ImGui::End();
        ImGui::Render();
    }
    std::string TopModal() const {
        const ImGuiWindow* modal = ImGui::GetTopMostPopupModal();
        return modal ? modal->Name : "";
    }
};
} // namespace

TEST(StartupPrompts_KeepCrashModalStableWhenBothFilesExist) {
    Prompts p;
    for (int i = 0; i < 8; ++i) {
        p.Frame();
        CHECK_EQ(p.TopModal(), std::string("Crash###crash-report"));
        CHECK_EQ(p.context->OpenPopupStack.Size, 1);
        if (i > 0) CHECK_FALSE(ImGui::GetTopMostPopupModal()->Hidden);
    }
    CHECK_EQ(p.recoveryFrames, 0);
    CHECK_EQ(p.crashFrames, 8);
    CHECK_TRUE(p.crash && p.recovery);
}

TEST(StartupPrompts_DismissalAdvancesThenReleasesModalInput) {
    Prompts p;
    p.Frame();
    p.Frame(true);
    CHECK_FALSE(p.crash);
    CHECK_TRUE(p.recovery);
    p.Frame();
    p.Frame();
    CHECK_EQ(p.TopModal(), std::string("Recover###Restore scene?"));
    p.Frame(false, true);
    CHECK_FALSE(p.recovery);
    p.Frame();
    CHECK_TRUE(p.TopModal().empty());
    CHECK_EQ(p.context->OpenPopupStack.Size, 0);
}

TEST(StartupPrompts_RecoveryWithoutCrashRemainsAvailable) {
    Prompts p;
    p.crash = false;
    for (int i = 0; i < 4; ++i) p.Frame();
    CHECK_EQ(p.TopModal(), std::string("Recover###Restore scene?"));
    CHECK_EQ(p.crashFrames, 0);
    CHECK_EQ(p.recoveryFrames, 4);
}

TEST(StartupPrompts_LegacyDispatchReplacesCrashEveryFrame) {
    Prompts p;
    for (int i = 0; i < 8; ++i) {
        p.Frame(false, false, true);
        CHECK_EQ(p.TopModal(), std::string("Recover###Restore scene?"));
        CHECK_TRUE(ImGui::GetTopMostPopupModal()->Hidden);
        // Demonstrates why submitting crash first is insufficient: recovery
        // owns the popup stack by the time the frame is rendered.
    }
    CHECK_TRUE(p.crash && p.recovery);
}
