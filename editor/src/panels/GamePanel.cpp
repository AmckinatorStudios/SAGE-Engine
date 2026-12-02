#include "GamePanel.h"

#include <algorithm>

#include <cstdint>

#include "imgui.h"

#include "EditorHost.h"
#include "sage/core/Config.h"
#include "../Localization.h"
#include "EditorIcons.h"
#include "EditorPrefs.h"
#include "../EditorTheme.h"
#include "ui/UI.h"
#include "../InspectorControls.h"
#include "sage/ui/UIInteraction.h"

namespace ictl = sage::editor::ictl;

namespace {
constexpr const char* kModePref = "game.display_window";
}

bool GamePanel::WindowMode() {
    if (m_windowMode < 0) m_windowMode = sage::editor::prefs::GetBool(kModePref, false) ? 1 : 0;
    return m_windowMode == 1;
}

void GamePanel::SetWindowMode(bool window) {
    m_windowMode = window ? 1 : 0;
    sage::editor::prefs::SetBool(kModePref, window);
}

void GamePanel::Draw(EditorHost& host, bool* open) {
    if (m_focusFrames > 0) {
        ImGui::SetNextWindowFocus();
        --m_focusFrames;
    }

    // Input belongs only to the image submitted in this frame.
    m_focused = false;
    m_platformWindow = nullptr;
    m_mouseInside = false;
    m_mouseDown = false;
    m_mouseX = m_mouseY = -1.0f;
    m_typed.clear();
    const bool windowMode = !host.InPlayMode() && WindowMode();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    if (!ImGui::Begin(EditorIcons::WindowTitle("game", T("Game"), "Game").c_str(), open,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }

    // Фокус запоминаем для ввода Play-режима (см. GamePanel::Focused).
    // RootAndChildWindows — чтобы клик по изображению внутри панели считался
    // фокусом самой панели.
    m_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    m_platformWindow = ImGui::GetWindowViewport() ? ImGui::GetWindowViewport()->PlatformHandle : nullptr;

    // ВЕРХНЯЯ ПОЛОСА: куда выводить игру. Окно игры настраивается в Game
    // Settings, здесь — только выбор «где смотреть». Переключать на ходу нельзя:
    // идущий запуск остаётся в том режиме, в котором начат.
    {
        const Sage::UI::Style& ui = Sage::UI::Get();
        const bool locked = host.InPlayMode() || host.ExternalGameRunning();
        const float pad = ui.SpacingSM;
        ImGui::SetCursorPos(ImVec2(pad, pad));
        const float width = ImGui::GetContentRegionAvail().x - pad;
        if (width >= 2.0f && ImGui::GetContentRegionAvail().y >= ImGui::GetFrameHeight() + pad) {
            ImGui::BeginDisabled(locked);
            const ictl::GroupItem modes[2] = {
                {"layout", T("Embedded"), T("Play inside the editor, in this panel"), !windowMode, true},
                {"window", T("Window"), T("Play in a separate game window (the real player)"), windowMode, true},
            };
            if (const int hit = ictl::ButtonGroup("##game_mode", modes, 2, ictl::ButtonLook::Standard, 0, width); hit >= 0)
                SetWindowMode(hit == 1);
            ImGui::EndDisabled();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + pad);
        }
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    auto message = [&](const char* text, float fraction) {
        const float pad = Sage::UI::Get().SpacingSM;
        const float width = avail.x - pad * 2.0f;
        if (width <= 0.0f || avail.y <= 0.0f) return;
        const ImVec2 base = ImGui::GetCursorPos();
        const ImVec2 textSize = ImGui::CalcTextSize(text, nullptr, false, width);
        ImGui::SetCursorPos(ImVec2(base.x + std::max(pad, (avail.x - textSize.x) * 0.5f),
                                  base.y + std::max(0.0f, (avail.y - textSize.y) * fraction)));
        ImGui::PushTextWrapPos(base.x + avail.x - pad);
        ImGui::TextDisabled("%s", text);
        ImGui::PopTextWrapPos();
    };
    if (windowMode) {
        message(host.ExternalGameRunning() ? T("The game is running in a separate window")
                                          : T("Press Play to run the game in a separate window"), 0.4f);
    } else if (!host.HasPrimaryCamera()) {
        message("No camera in scene\nAdd a CameraComponent (Inspector > Camera > Add Camera)", 0.42f);
    } else if (avail.x >= 8 && avail.y >= 8) {
        // КАДР — В РАЗРЕШЕНИИ ИГРЫ, а не в размере панели.
        //
        // Раньше игра рисовалась ровно в панель, и от этого было две беды.
        // Первая видна сразу: панель почти никогда не совпадает по соотношению
        // сторон с окном игры, а интерфейс сверстан под ЕГО пропорции — то
        // есть «игровое окно» показывало не то, что увидит игрок. Вторая
        // всплыла с редактором интерфейса: он тоже просит кадр, но в
        // разрешении игры, и два размера дрались каждый кадр — буфер
        // пересоздавался по два раза за кадр, а картинка доставалась тому, кто
        // попросил последним.
        //
        // Теперь размер один, а панель ВПИСЫВАЕТ его с полями по краям.
        const sage::EngineConfig& cfg = host.Settings();
        const int gw = std::max(64, cfg.Width);
        const int gh = std::max(64, cfg.Height);
        host.SetGameViewportSize(gw, gh);

        const float k = std::min(avail.x / (float)gw, avail.y / (float)gh);
        const ImVec2 size((float)gw * k, (float)gh * k);
        const ImVec2 base = ImGui::GetCursorScreenPos();
        const ImVec2 pos(base.x + (avail.x - size.x) * 0.5f,
                         base.y + (avail.y - size.y) * 0.5f);
        // Поля вокруг кадра — тёмные: граница игрового окна должна быть видна.
        ImGui::GetWindowDrawList()->AddRectFilled(
            base, ImVec2(base.x + avail.x, base.y + avail.y), IM_COL32(16, 17, 20, 255));
        ImGui::SetCursorScreenPos(pos);
        // Текстура OpenGL идёт снизу-вверх — переворот по V.
        ImTextureID tex = (ImTextureID)(std::intptr_t)host.GameTexture();
        ImGui::Image(tex, size, ImVec2(0, 1), ImVec2(1, 0));

        // Курсор в пикселях ИГРОВОГО КАДРА: интерфейс игры сверстан под них, а
        // мышь приходит в координатах окна редактора. Делим на масштаб показа —
        // раньше его не было, потому что кадр и панель совпадали.
        const ImVec2 mouse = ImGui::GetMousePos();
        const float scale = k > 0.0001f ? k : 1.0f;
        m_mouseX = (mouse.x - pos.x) / scale;
        m_mouseY = (mouse.y - pos.y) / scale;
        m_mouseInside = ImGui::IsItemHovered() && m_mouseX >= 0.0f && m_mouseY >= 0.0f &&
                        m_mouseX < (float)gw && m_mouseY < (float)gh;
        m_mouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    } else {
        m_mouseInside = false;
    }

    // Символы — очередью ImGui, а не опросом клавиш: буква зависит от раскладки
    // и композиции, и собрать её из кодов клавиш нельзя (ровно та же причина,
    // по которой плеер слушает char-колбэк окна, а не GLFW_KEY_*).
    m_typed.clear();
    if (m_focused) {
        const ImGuiIO& io = ImGui::GetIO();
        for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
            sage::ui::AppendUtf8(m_typed, (unsigned int)io.InputQueueCharacters[i]);
        }
    }

    ImGui::End();
    ImGui::PopStyleVar();
}
