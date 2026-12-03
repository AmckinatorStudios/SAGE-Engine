#include "Project.h"

#include "sage/assets/GameInfo.h"
#include "sage/assets/UserContent.h"
#include "sage/core/AtomicFile.h"
#include "sage/core/FormatVersion.h"

#include <fstream>
#include <nlohmann/json.hpp>
#include "sage/core/Log.h"
#include "sage/lang/ApiRegistry.h"
#include "sage/scripting/ProcessLanguage.h"
#include "sage/scripting/ScriptEngine.h"
#include "sage/assets/AssetDatabase.h"
#include "sage/assets/SaveGame.h"
#include "sage/core/Paths.h"
#include "sage/scene/Prefab.h"

namespace fs = std::filesystem;
using json = nlohmann::json;

bool Project::CreateNew(const fs::path& baseDir, const std::string& name, std::string& error) {
    if (name.empty()) { error = "Project name is empty"; return false; }
    std::error_code ec;
    const fs::path dir = fs::absolute(baseDir / name, ec).lexically_normal();
    if (ec) { error = "Failed to resolve project directory: " + ec.message(); return false; }
    if (fs::exists(dir) && !fs::is_empty(dir, ec)) {
        error = "Directory already exists and is not empty: " + dir.string();
        return false;
    }
    fs::create_directories(dir / "assets" / "Scenes", ec);
    if (ec) { error = "Failed to create project directories: " + ec.message(); return false; }

    json j;
    j["sage_project_version"] = 1;
    j["name"] = name;
    j["saveId"] = sage::AssetGuid::Generate().ToString();
    // Новый проект начинается с main: редактор создаёт эту сцену сам, и
    // оставить поле пустым значило бы, что первая же сборка снова угадывает.
    j["startScene"] = "main";
    std::ofstream file(dir / "project.sageproj");
    if (!file.is_open()) { error = "Failed to write project file"; return false; }
    file << j.dump(2);
    file.close();
    if (!file) { error = "Failed to write project file"; return false; }

    m_dir = dir;
    m_name = name;
    m_startScene = "main";
    m_loaded = true;
    // ТО ЖЕ, что при открытии существующего проекта.
    //
    // Раньше этого здесь не было, и разница выходила не косметическая: база
    // ассетов узнавала корень проекта только в Open, а до тех пор
    // AssetDatabase::LocatePath отдавала путь как есть. То есть в ТОЛЬКО ЧТО
    // созданном проекте — самый обычный сценарий «File > New Project, кладу
    // свои модели» — ссылка вида «assets/models/герой.obj» искалась от рабочего
    // каталога РЕДАКТОРА, файла там не было, и ассет не грузился. Лечилось
    // случайно: закрыть и открыть проект заново.
    Adopt();
    LOG_INFO("Editor") << "Project created: " << dir.string();
    return true;
}

void Project::MigrateLegacyScenes() {
    std::error_code ec;
    const fs::path legacy = LegacyScenesDir();
    if (!fs::is_directory(legacy, ec)) return;
    // Переносим ВСЁ содержимое старой папки — сцены вместе с их .meta (в нём
    // GUID: ссылки на сцену не рвутся) и вложенными папками уровней. Файл с
    // тем же именем на новом месте не трогаем: затереть чужую сцену хуже, чем
    // оставить старую папку, — она останется, и об этом скажет лог.
    int moved = 0, kept = 0;
    for (const fs::directory_entry& e : fs::directory_iterator(legacy, ec)) {
        const fs::path target = ScenesDir() / e.path().filename();
        std::error_code mv;
        if (fs::exists(target, mv)) { ++kept; continue; }
        fs::rename(e.path(), target, mv);
        if (mv) {
            // Другой диск или занятый файл — копия, а исходник остаётся.
            fs::copy(e.path(), target, fs::copy_options::recursive, mv);
            if (mv) { ++kept; continue; }
            fs::remove_all(e.path(), mv);
        }
        ++moved;
    }
    if (fs::is_empty(legacy, ec)) fs::remove(legacy, ec);
    if (moved)
        LOG_INFO("Editor") << "Сцены проекта перенесены в assets/Scenes: " << moved
                           << (kept ? " (часть осталась в scenes/: имена совпали)" : "");
    if (kept)
        LOG_WARN("Editor") << "В " << legacy.string() << " остались файлы (" << kept
                           << "): в assets/Scenes уже есть файлы с теми же именами. Перенесите их вручную.";
}

void Project::Adopt() {
    // Validate fallible descriptor reads before changing any active services.
    std::string saveId, saveError;
    if (!sage::save::EnsureProjectSaveId(sage::PathToUtf8(m_dir), saveId, saveError))
        throw std::runtime_error("Cannot configure project saves: " + saveError);
    sage::assets::GameInfo info;
    if (!sage::assets::LoadGameInfo(m_dir, info))
        throw std::runtime_error("Cannot read project game metadata");
    std::error_code ec;
    fs::create_directories(ScenesDir(), ec);
    fs::create_directories(AssetsDir(), ec);
    // До сканирования базы: .meta сцен должны оказаться на новом месте раньше,
    // чем база запомнит пути.
    MigrateLegacyScenes();

    // База ассетов: сканируется ДО загрузки сцены, иначе сцена спрашивала бы
    // про GUID'ы у пустой базы и каждая ссылка выглядела бы сломанной.
    // Смена проекта сбрасывает базу целиком: записи одного проекта в другом
    // означают ответы про файлы, которых там нет.
    sage::AssetDatabase::Instance().Clear();
    sage::AssetDatabase::Instance().ScanProject(sage::PathToUtf8(m_dir));

    sage::scene::ClearPrefabCache();   // префабы прошлого проекта тут ни при чём

    // Языки проекта (scripting/languages.json) — сразу при открытии: инспектор
    // показывает поля их скриптов, браузер файлов узнаёт их как скрипты.
    sage::scripting::LoadProjectLanguages(m_dir);
    InstallScriptApiHints();
    // Publish save/user-folder identities only after project setup succeeds.
    sage::save::SetGameIdentity(m_name, saveId);
    sage::assets::usercontent::Configure(info.UserFolders, {}, m_dir);
}

// ============================================================================
//  ПОДСКАЗКА ПО API — РЯДОМ С ПРОЕКТОМ, А НЕ В ИНСТРУКЦИИ
//
//  Скрипты пишут не в SAGE: своего редактора кода у движка нет намеренно (см.
//  editor/src/CodeEditorApp.h), .lua открывается в VS Code, Neovim, JetBrains.
//  И до сих пор там не было НИ ОДНОЙ подсказки: движок даёт под три сотни
//  функций в двух с половиной десятках модулей, а редактор не знает ни имени,
//  ни аргументов. Узнать, как называется функция и что она берёт, можно было
//  только чтением исходников движка на C++ — то есть никак.
//
//  Кладём два файла:
//    .sage/api/sage.lua — описание API на языке аннотаций LuaLS/EmmyLua. Это
//      не «файл для VS Code»: за подсказками к Lua почти в каждом редакторе
//      стоит один и тот же lua-language-server (VS Code, Neovim, Zed, Helix)
//      либо совместимый с ним EmmyLua (JetBrains). Один файл — все редакторы.
//    .luarc.json — строка, которая говорит серверу, где лежит описание.
//
//  ОБНОВЛЯЕТСЯ КАЖДОЕ ОТКРЫТИЕ, а не только при создании: движок дорастает
//  новыми функциями, и подсказка, застрявшая на версии, в которой проект
//  завели, начинает ВРАТЬ — предлагает то, чего уже нет, и молчит о том, что
//  появилось. Врущая подсказка хуже отсутствующей: отсутствующую человек
//  компенсирует документацией, а врущей он верит.
//
//  .luarc.json — ТОЛЬКО ЕСЛИ ЕГО НЕТ. Это файл настроек ЧЕЛОВЕКА: он мог
//  дописать туда свои библиотеки, версию Lua, правила проверок. Переписывать
//  его каждым открытием проекта значит стирать чужую работу молча.
// ============================================================================
void Project::InstallScriptApiHints() const {
    std::error_code ec;
    const fs::path source = sage::PathFromUtf8(sage::EngineAssetPath("assets/api/sage.lua"));
    const bool hasSource = fs::exists(source, ec);
    if (ec)
        LOG_WARN("Editor") << "Подсказка по API не обновилась: exists ("
                           << ec.category().name() << " " << ec.value() << ": " << ec.message()
                           << "): " << sage::PathToUtf8(source);
    if (!hasSource) return;   // сборка без подсказки — не повод шуметь

    const fs::path apiDir = m_dir / ".sage" / "api";
    fs::create_directories(apiDir, ec);
    if (ec) {
        LOG_WARN("Editor") << "Подсказка по API не обновилась: create_directories ("
                           << ec.category().name() << " " << ec.value() << ": " << ec.message()
                           << "): " << sage::PathToUtf8(apiDir);
        return;
    }
    const std::string hintPath = sage::PathToUtf8(apiDir / "sage.lua");
    std::string err;
    if (!sage::CopyFileAtomic(sage::PathToUtf8(source), hintPath, err)) {
        LOG_WARN("Editor") << "Подсказка по API не обновилась: " << err;
        return;
    }

    // Из каталога API (sage/lang/ApiRegistry.h): функции модулей игры и
    // плагинов — их статичный sage.lua не знает — и весь каталог в JSON для
    // инструментов других языков. Каталог наполняет состояние скриптов; если
    // его ещё не заводили, хватит одного пробного.
    if (sage::lang::ApiRegistry::Instance().All().empty()) ScriptEngine probe;
    sage::lang::ApiRegistry own;
    for (sage::lang::ApiEntry e : sage::lang::ApiRegistry::Instance().All())
        if (e.Origin != "engine") own.Add(std::move(e));
    const bool catalogSaved = sage::WriteFileAtomic(sage::PathToUtf8(apiDir / "sage_catalog.lua"),
                                                   own.ToLuaHints(), err);
    if (!catalogSaved) LOG_WARN("Editor") << "Каталог Lua API не обновился: " << err;
    const bool registrySaved = sage::WriteFileAtomic(sage::PathToUtf8(apiDir / "sage_api.json"),
                                                    sage::lang::ApiRegistry::Instance().ToJson(), err);
    if (!registrySaved) LOG_WARN("Editor") << "Каталог API в JSON не обновился: " << err;
    if (catalogSaved && registrySaved) LOG_INFO("Editor") << "Подсказка по скриптовому API обновилась: " << hintPath;

    const fs::path luarc = m_dir / ".luarc.json";
    if (fs::exists(luarc, ec)) return;
    std::ofstream f(luarc);
    if (!f.is_open()) return;
    f << R"({
  "$schema": "https://raw.githubusercontent.com/LuaLS/vscode-lua/master/setting/schema.json",
  "runtime.version": "Lua 5.4",
  "workspace.library": [".sage/api"],
  "diagnostics.globals": ["OnStart", "OnUpdate", "OnMessage"]
}
)";
}

std::string Project::AssetRef(const fs::path& path) const {
    if (path.empty()) return {};
    if (!m_loaded) return path.generic_string();

    std::error_code ec;
    // weakly_canonical, а не relative по строкам: путь мог прийти с «..», с
    // символической ссылкой или просто в другом регистре диска, и сравнение
    // строк объявило бы файл проекта чужим.
    const fs::path full = fs::weakly_canonical(path, ec);
    const fs::path root = fs::weakly_canonical(m_dir, ec);
    if (ec) return path.generic_string();

    const fs::path rel = fs::relative(full, root, ec);
    if (ec || rel.empty()) return path.generic_string();
    const std::string text = rel.generic_string();
    // «..» в начале — файл лежит выше проекта, то есть вне его.
    if (text.rfind("..", 0) == 0) return path.generic_string();
    return text;
}

bool Project::SetStartScene(const std::string& name, std::string& error) {
    if (!m_loaded) { error = "Проект не открыт"; return false; }

    // ЧИТАЕМ-ПРАВИМ-ПИШЕМ, а не пишем заново: в project.sageproj может лежать
    // то, чего эта версия редактора не знает (настройки сборки, поля будущих
    // версий), и переписать файл «своими» полями значило бы молча стереть их.
    json j;
    {
        std::ifstream in(ProjectFile());
        if (in) {
            try {
                in >> j;
            } catch (const std::exception&) {
                j = json::object(); // битый файл перезапишем целиком — лучше, чем не запустить игру
            }
        }
    }
    // Файла нет (удалили руками) или в нём не объект — начинаем с пустого:
    // value() у null бросает исключение и ронял редактор целиком.
    if (!j.is_object()) j = json::object();
    j["sage_project_version"] = j.value("sage_project_version", 1);
    j["name"] = m_name;
    j["startScene"] = name;

    std::ofstream out(ProjectFile());
    if (!out.is_open()) { error = "Не удалось записать project.sageproj"; return false; }
    out << j.dump(2);
    if (!out) { error = "Не удалось записать project.sageproj"; return false; }
    m_startScene = name;
    LOG_INFO("Editor") << "Стартовая сцена проекта: " << (name.empty() ? "(не задана)" : name);
    return true;
}

namespace {
// Файл проекта: тот же закон версий, что у остальных форматов
// (sage/core/FormatVersion.h). Номер писался всегда, а читался — никогда.
const sage::format::Spec& ProjectFormat() {
    static const sage::format::Spec spec{"sage_project_version", 1, "проект", {}};
    return spec;
}
} // namespace

bool Project::Open(const fs::path& fileOrDir, std::string& error) {
    Project candidate;
    if (!candidate.PrepareOpen(fileOrDir, error)) return false;
    try {
        candidate.Adopt();
    } catch (const std::exception& e) {
        error = std::string("Cannot activate project: ") + e.what();
        return false;
    }
    *this = std::move(candidate);
    LOG_INFO("Editor") << "Project opened: " << m_name << " (" << sage::PathToUtf8(m_dir) << ")";
    return true;
}

bool Project::PrepareOpen(const fs::path& fileOrDir, std::string& error) {
    std::error_code ec;
    fs::path file = fs::absolute(fileOrDir, ec).lexically_normal();
    if (ec) { error = "Failed to resolve project path: " + ec.message(); return false; }
    if (fs::is_directory(file, ec)) file /= "project.sageproj";
    if (!fs::exists(file, ec)) { error = "Project file not found: " + sage::PathToUtf8(file); return false; }

    std::ifstream in(file);
    json j;
    try {
        in >> j;
        in.close(); // Windows cannot atomically replace the descriptor while it is open.
        if (!sage::format::Upgrade(j, ProjectFormat(), error)) return false;
        const std::string name = j.value("name", sage::PathToUtf8(file.parent_path().filename()));
        const std::string startScene = j.value("startScene", std::string());
        // Adopt reads game metadata too; reject its type errors before mutation.
        sage::assets::GameInfo::FromProject(j);
        std::string saveId;
        if (!sage::save::EnsureProjectSaveId(sage::PathToUtf8(file.parent_path()), saveId, error)) return false;
        m_dir = file.parent_path();
        m_name = name;
        m_startScene = startScene;
        m_loaded = true;
        return true;
    } catch (const std::exception& e) {
        error = std::string("Invalid project file: ") + e.what();
        return false;
    }
}
