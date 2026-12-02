#pragma once
#include <functional>
#include <memory>
#include <thread>
#include <string>
#include <vector>

class Scene;

// ---------------------------------------------------------------------------
// Планировщик систем кадра.
//
// ЗАЧЕМ. Порядок «скрипты -> физика -> анимация -> частицы -> звук» до этого
// был записан РУКАМИ в каждом потребителе: рантайм, редактор, игры. Копии
// разошлись — и не гипотетически: в одной игре скрипты вызывались ПОСЛЕ шага
// физики, то есть заданная скриптом скорость применялась на кадр позже, чем в
// рантайме. Такую разницу невозможно заметить в редакторе и мучительно ловить
// в игре, потому что «иногда управление немного залипает» — это не сообщение
// об ошибке.
//
// Ровно та же болезнь уже была у проходов рендера, и там её вылечил
// ScenePasses: последовательность записана ОДИН раз. Здесь то же лекарство для
// логики кадра.
//
// СТАДИИ ФИКСИРОВАНЫ, порядок внутри стадии задаётся числом. Свободный список
// «систем с приоритетами» выглядит гибче, но на деле означает, что порядок
// зависит от того, кто в каком порядке зарегистрировался, — а именно этого мы
// и избегаем. Стадия отвечает на вопрос «до или после физики», и ответ на него
// не должен зависеть от порядка вызовов Add.
//
// Использование:
//     SystemScheduler sched;
//     RegisterCoreSystems(sched, {.Scripts = &scripts, .Physics = &physics});
//     sched.Add(Stage::Update, "мойИИ", [](Scene& s, float dt) { ... });
//     ...
//     sched.Run(scene, dt);   // каждый кадр
// ---------------------------------------------------------------------------
namespace sage {

// Стадии кадра в порядке выполнения. Между ними — гарантия: всё из предыдущей
// стадии выполнено полностью.
enum class Stage {
    // Ввод, таймеры, всё, что готовит данные для игровой логики.
    PreUpdate,
    // Игровая логика: скрипты, ИИ, правила. Здесь задают скорости и намерения.
    Update,
    // Шаг симуляции. После него позиции тел — уже новые.
    Physics,
    // То, что обязано видеть РЕЗУЛЬТАТ физики: анимация (её IK ставит ноги на
    // ту землю, которую посчитала физика), камера следования, привязки.
    PostPhysics,
    // Частицы, звук — потребители готового состояния мира.
    Effects,
    // Последнее перед отрисовкой: интерфейс, отладочная визуализация.
    LateUpdate,
};

const char* StageName(Stage stage);

class SystemScheduler {
public:
    SystemScheduler() = default;
    SystemScheduler(const SystemScheduler&) = delete;
    SystemScheduler& operator=(const SystemScheduler&) = delete;
    // All access and destruction belong to the constructing thread. Foreign
    // thread access throws logic_error before touching scheduler state.
    // Run uses a stable snapshot: Add/Remove/Clear affect the NEXT Run;
    // Count/Order immediately reflect changes. Removed/replaced callbacks stay
    // alive through the current Run. Successful changes survive callback errors.
    // Recursive Run throws logic_error. Destruction during Run is forbidden.

    // Система кадра. Сцена и шаг времени — всё, что ей полагается: система,
    // которой нужно что-то ещё, захватывает это замыканием, и движку незачем
    // знать, что именно.
    using SystemFn = std::function<void(Scene& scene, float dt)>;

    // order — порядок ВНУТРИ стадии (меньше идёт раньше). Имена уникальны:
    // повторная регистрация под тем же именем ЗАМЕНЯЕТ систему, а не добавляет
    // вторую. Иначе перезапуск Play-режима, который переподключает скрипты,
    // копил бы их дубликаты кадр за кадром.
    void Add(Stage stage, std::string name, SystemFn fn, int order = 0);
    bool Remove(const std::string& name);
    void Clear();

    // Выполняет все системы по стадиям и порядку. Исключение из системы не
    // роняет кадр: остальные обязаны отработать, а сообщение уходит в лог —
    // упавший скрипт не должен уносить с собой физику и рендер.
    void Run(Scene& scene, float dt);

    int Count() const { CheckOwner(); return (int)m_systems.size(); }
    // Имена систем в порядке выполнения — для отладки и тестов.
    std::vector<std::string> Order() const;

    // Сколько миллисекунд заняла каждая система в последнем кадре. Профайлер
    // движка знает только про «Обновление» целиком; здесь видно, КАКАЯ система
    // съела кадр, а это и есть первый вопрос при просадке.
    struct Timing {
        std::string Name;
        Stage InStage = Stage::Update;
        float Milliseconds = 0.0f;
    };
    const std::vector<Timing>& LastTimings() const { CheckOwner(); return m_timings; }
    void SetProfilingEnabled(bool on) { CheckOwner(); m_profiling = on; }

private:
    struct Entry {
        Stage InStage = Stage::Update;
        int Order = 0;
        std::string Name;
        SystemFn Fn;
    };
    void CheckOwner() const;
    void Sort();

    const std::thread::id m_owner = std::this_thread::get_id();
    bool m_running = false;
    std::vector<std::shared_ptr<Entry>> m_systems;
    std::vector<Timing> m_timings;
    bool m_profiling = true;
    bool m_dirty = false;
};

} // namespace sage
