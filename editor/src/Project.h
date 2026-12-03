#pragma once
#include <filesystem>
#include <string>

// ---------------------------------------------------------------------------
// Project — проект игры в редакторе. Проект = папка с файлом project.sageproj
// (JSON: имя, версия формата) и стандартными подпапками:
//   <dir>/project.sageproj
//   <dir>/scenes/   — файлы сцен .sage
//   <dir>/assets/   — ассеты игры (модели, текстуры, скрипты, звук)
// Редактор создаёт проекты (File > New Project), открывает существующие и
// сохраняет/грузит сцены внутрь scenes/. Игры на движке остаются независимыми:
// проект — это сущность редактора, движку о нём знать не нужно.
// ---------------------------------------------------------------------------
class Project {
public:
    bool Loaded() const { return m_loaded; }
    const std::string& Name() const { return m_name; }
    const std::filesystem::path& Dir() const { return m_dir; }
    // СЦЕНЫ — В ASSETS, в своей папке: их видно в панели Assets рядом с
    // остальным, они переносятся и переименовываются тем же способом, а
    // сцена, созданная из панели, — та же сцена, что и в списке «Файл».
    // Раньше они жили в <проект>/scenes, мимо панели. Старые проекты при
    // открытии переносятся сами (см. MigrateLegacyScenes).
    std::filesystem::path ScenesDir() const { return m_dir / "assets" / "Scenes"; }
    std::filesystem::path LegacyScenesDir() const { return m_dir / "scenes"; }
    std::filesystem::path AssetsDir() const { return m_dir / "assets"; }
    std::filesystem::path ProjectFile() const { return m_dir / "project.sageproj"; }

    // --- СТАРТОВАЯ СЦЕНА -----------------------------------------------------
    //
    // С КАКОЙ СЦЕНЫ НАЧИНАЕТСЯ ИГРА — это решение автора, и оно обязано лежать
    // в проекте. Раньше его не было вовсе: собранная игра брала
    // scenes/main.sage, а если её нет — ПЕРВУЮ ПО АЛФАВИТУ. То есть уровень,
    // названный «arena», молча становился началом игры, а переименование файла
    // меняло то, что увидит игрок при запуске. Найти это можно было только
    // собрав игру и запустив её.
    //
    // Хранится ИМЕНЕМ без папки и расширения ("main") — ровно так же, как его
    // пишут в скрипте (`scene:Load("level2")`). Пусто — прежнее поведение:
    // main.sage, иначе первая по алфавиту.
    const std::string& StartScene() const { return m_startScene; }
    // Записывает выбор в project.sageproj СРАЗУ: настройка, живущая только в
    // памяти редактора, теряется при закрытии — и именно тогда, когда человек
    // уверен, что уже всё настроил.
    bool SetStartScene(const std::string& name, std::string& error);

    // Создаёт <baseDir>/<name>/ с project.sageproj, scenes/ и assets/ и делает
    // проект текущим. false + error, если папка занята или запись не удалась.
    bool CreateNew(const std::filesystem::path& baseDir, const std::string& name, std::string& error);

    // Открывает существующий проект: путь к project.sageproj или к папке с ним.
    bool Open(const std::filesystem::path& fileOrDir, std::string& error);
    // Read and validate without activating project services or clearing caches.
    // Legacy save identity may be persisted; editor documents remain untouched.
    bool PrepareOpen(const std::filesystem::path& fileOrDir, std::string& error);

    // Путь ассета в том виде, в каком его надо ЗАПИСАТЬ в сцену, материал или
    // компонент: относительно корня проекта, через '/'.
    //
    // ЗАЧЕМ. Панель Assets и файловые диалоги отдают АБСОЛЮТНЫЙ путь
    // («/home/вася/Проекты/Игра/assets/models/герой.obj»), и до сих пор он в
    // таком виде и уезжал в сцену. В редакторе на этой машине всё работало —
    // и ровно там заканчивалось. Собранная игра делает chdir в свою папку и
    // ищет «assets/models/герой.obj»; абсолютного пути с чужой машины у неё
    // нет, поэтому модель молча не грузилась, а сцена показывала пустоту.
    // Тот же результат давали перенос проекта в другую папку, второй
    // компьютер и любой архив, отданный товарищу.
    //
    // Путь ВНЕ проекта возвращается как есть: сослаться на файл в чужой папке
    // — законное временное состояние (человек только что выбрал модель в
    // «Загрузках»), и подменять его выдуманным относительным было бы враньём.
    // Такой ассет становится переносимым, когда его вносят в проект (Импорт в
    // панели Assets).
    std::string AssetRef(const std::filesystem::path& path) const;

    void Close() {
        m_loaded = false;
        m_name.clear();
        m_dir.clear();
        m_startScene.clear();
    }

    // Сделать m_dir/m_name ДЕЙСТВУЮЩИМ проектом: подпапки, база ассетов, имя
    // для сохранений, сброс кэша префабов. Общее для CreateNew и Open — и это
    // не «вынес дубликат»: раньше всё это делал только Open, и созданный
    // проект оставался наполовину подключённым (см. комментарий в CreateNew).
    //
    // Публичный, потому что зовёт и создание проекта ИЗ ГОТОВОГО ШАБЛОНА: там
    // файлы появляются в папке ПОСЛЕ CreateNew (копированием), и база ассетов
    // обязана увидеть их, а не пустой каркас.
    void Adopt();

    // Перенос сцен из <проект>/scenes в assets/Scenes (проекты до этого
    // правила). Зовётся при открытии; безопасен повторно.
    void MigrateLegacyScenes();

private:
    // Кладёт рядом с проектом описание скриптового API для редактора кода
    // (.sage/api/sage.lua) и .luarc.json, который на него показывает.
    // Зовётся из Adopt: подсказка обязана быть свежей, а не той, что была при
    // создании проекта. Подробности — в .cpp.
    void InstallScriptApiHints() const;

    bool m_loaded = false;
    std::string m_name;
    std::string m_startScene;
    std::filesystem::path m_dir;
};
