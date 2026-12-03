#include "ScriptEngine.h"
#include "sage/ui/UIDemos.h"
#include "sage/ui/UIShowcase.h"
#include "sage/ui/UIIcons.h"
#include "sage/ui/UISceneSystem.h"
#include "sage/ui/UI.h"

void ScriptEngine::RegisterUIActions() {
    // Список доступных векторных иконок — чтобы игра могла проверить имя, а не
    // узнавать об опечатке по пустому месту в интерфейсе.
    Bind("ui", "HasIcon", "HasIcon", [](const std::string& name) {
        return sage::ui::HasIcon(name);
    });
    Bind("ui", "IconNames", "IconNames", [this]() -> sol::table {
        sol::table list = m_lua.create_table();
        int i = 1;
        for (const std::string& n : sage::ui::IconNames()) list[i++] = n;
        return list;
    });

    // Собирает боевой интерфейс (инвентарь + дерево навыков) из компонентов
    // в сцену — плотный реальный экран одним вызовом. Возвращает id корня.
    Bind("ui", "SpawnShowcase", "SpawnUIShowcase", [this]() -> int {
        if (!m_scene) throw std::runtime_error("SpawnUIShowcase: сцена не привязана");
        return sage::ui::BuildShowcase(*m_scene);
    });

    // Готовый экран интерфейса: «menu», «hud», «settings» (см. sage/ui/UIDemos.h).
    // Не украшение: это работающий образец того, как из частей собирают экран, —
    // его можно поставить в сцену и разобрать в инспекторе.
    Bind("ui", "SpawnDemo", "SpawnUIDemo", [this](const std::string& name) -> int {
        if (!m_scene) throw std::runtime_error("SpawnUIDemo: сцена не привязана");
        const int id = sage::ui::BuildDemo(*m_scene, name);
        if (id < 0) {
            std::string known;
            for (const std::string& n : sage::ui::DemoNames()) {
                if (!known.empty()) known += ", ";
                known += n;
            }
            throw std::runtime_error("SpawnUIDemo: нет демо '" + name + "'; есть: " + known);
        }
        return id;
    });

    // Что нажали в интерфейсе за этот кадр — ПО ИМЕНИ ДЕЙСТВИЯ.
    //
    // Раньше игра узнавала о нажатии по номеру сущности, который меняется при
    // любой пересборке сцены: связь меню с логикой держалась на числе, которое
    // нигде не записано. Имя задаётся рядом с кнопкой в инспекторе.
    Bind("ui", "ClickedAction", "UIClickedAction", [this]() -> std::string {
        if (!m_scene) return {};
        for (auto e : m_scene->Registry().view<sage::ui::Interactable>()) {
            const auto& act = m_scene->Registry().get<sage::ui::Interactable>(e);
            if (act.Runtime.Clicked && !act.Action.empty()) return act.Action;
        }
        return {};
    });

    // Курсор в координатах интерфейса и то, что мышь сделала за кадр.
    //
    // Ради перетаскивания предметов: пока игра знала только «щёлкнули по
    // такому-то действию», перенести вещь из ячейки в ячейку было нечем —
    // щелчок это нажатие и отпускание на ОДНОМ элементе, а перенос на разных.
    // Плюс сам предмет надо нарисовать под курсором, а точки курсора в
    // координатах кадра у скрипта не было вовсе: у окна свои координаты, у
    // letterbox-кадра свои, у холста свой масштаб.
    Bind("ui", "Cursor", "UICursor", [this]() -> glm::vec2 {
        return m_scene ? m_scene->UiFrame.Cursor : glm::vec2(-1.0f);
    });
    // Размер кадра в координатах интерфейса. Нужен всему, что игра ставит
    // ПОД КУРСОР: подсказке и перетаскиваемой вещи надо отпрыгивать от краёв,
    // а размера кадра у скрипта нет — окно, letterbox и масштаб холста дают
    // три разных числа.
    Bind("ui", "ScreenSize", "UIScreenSize", [this]() -> glm::vec2 {
        return m_scene ? m_scene->UiFrame.Size : glm::vec2(0.0f);
    });
    Bind("ui", "MouseDown", "UIMouseDown", [this]() -> bool {
        return m_scene && m_scene->UiFrame.MouseDown;
    });
    Bind("ui", "PressedAction", "UIPressedAction", [this]() -> std::string {
        return m_scene ? m_scene->UiFrame.PressedAction : std::string();
    });
    Bind("ui", "ReleasedAction", "UIReleasedAction", [this]() -> std::string {
        return m_scene ? m_scene->UiFrame.ReleasedAction : std::string();
    });

    // Что под курсором — тем же именем действия. Пара к ClickedAction, и нужна
    // ровно там же, где она: подсказка о предмете, из чего он делается и чего
    // не хватает, показывается ДО щелчка, а не после. Без этого игре пришлось
    // бы опрашивать поле Hovered у каждого слота инвентаря каждый кадр.
    Bind("ui", "HoveredAction", "UIHoveredAction", [this]() -> std::string {
        if (!m_scene) return {};
        for (auto e : m_scene->Registry().view<sage::ui::Interactable>()) {
            const auto& act = m_scene->Registry().get<sage::ui::Interactable>(e);
            if (act.Runtime.Hovered && !act.Action.empty()) return act.Action;
        }
        return {};
    });
}
