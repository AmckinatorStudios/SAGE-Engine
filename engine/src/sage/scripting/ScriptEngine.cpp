#include "ScriptEngine.h"
#include "sage/assets/AssetDatabase.h"
#include "sage/assets/Pack.h"
#include "sage/core/Log.h"
#include "sage/core/Paths.h"
#include "sage/scripting/ScriptModules.h"
#include "sage/scripting/LuaHandlerStore.h"
#include "sage/scripting/ScriptApi.h"
#include "sage/scripting/ScriptTasks.h"
#include "sage/render/ResourceManager.h"
#include "sage/render/SkinnedModel.h"
#include "sage/render/Camera.h"
#include "sage/render/ParticleSystem.h"
#include "sage/render/BillboardSystem.h"
#include "sage/physics/Ragdoll.h"
#include "sage/physics/PhysicsScene.h"
#include "sage/ui/UIShowcase.h"
#include "sage/ui/UISceneSystem.h"
#include "sage/ui/UIIcons.h"
#include "sage/audio/AudioEngine.h"
#include "sage/ai/World.h"
#include "sage/scene/Scene.h"
#include "sage/input/InputSystem.h"
#include <algorithm>
#include <filesystem>
#include <system_error>
#include <cctype>
#include <optional>


ScriptEngine::~ScriptEngine() = default;

ScriptEngine::ScriptEngine() {
    // package открыт ради require: игра крупнее одного экрана кода должна
    // раскладываться по модулям, а общий код (воксельное ядро, утилиты)
    // писаться один раз, а не копироваться в каждый скрипт сущности. io/os
    // по-прежнему закрыты — скриптам игры незачем читать диск и звать процессы.
    m_lua.open_libraries(sol::lib::base, sol::lib::math, sol::lib::string,
                          sol::lib::table, sol::lib::coroutine, sol::lib::package);
    // Пути поиска модулей задаёт ХОСТ через AddScriptSearchPath (папка скриптов
    // проекта). Дефолтный package.path указывает в системные каталоги Lua,
    // которых у игрока нет, и только мешает диагностике — обнуляем. cpath
    // обнуляем насовсем: подгрузка нативных .so/.dll из Lua игре не нужна.
    m_lua["package"]["path"] = "";
    m_lua["package"]["cpath"] = "";
    RegisterModuleLoader();
    // Подписчики sage.events получают НАГРУЗКУ: ту таблицу, что послал
    // скрипт, или — для события из C++ (кнопка, движок) — таблицу {value,
    // sender, object}, чтобы обработчик знал, КТО прислал.
    m_events = std::make_unique<sage::scripting::LuaHandlerStore>(
        [this](const sol::protected_function& fn, const sage::events::Event& e, int) {
            sol::object payload;
            if (const sol::object* raw = std::any_cast<sol::object>(&e.Payload)) {
                payload = *raw;
            } else {
                sol::table t = m_lua.create_table();
                t["value"] = ValueToLua(e.Arg);
                t["sender"] = e.Sender;
                if (m_scene && e.Sender > 0) {
                    GameObject from = m_scene->Get(e.Sender);
                    if (from.Valid()) t["object"] = from;
                }
                payload = t;
            }
            sol::protected_function_result r = payload.valid() ? fn(payload) : fn();
            if (!r.valid()) {
                const sol::error err = r;
                LOG_ERROR("ScriptEngine") << "Ошибка в обработчике события '" << e.Name
                                          << "': " << err.what();
            }
        });
    RegisterEngineApi();
}

// --- require ЧЕРЕЗ vfs --------------------------------------------------------
//
// СОБРАННАЯ ИГРА НЕ МОГЛА ЗАГРУЗИТЬ НИ ОДНОГО МОДУЛЯ. Скрипт сущности движок
// читает через vfs (в собранной игре проект лежит одним файлом game.sagepak, и
// с диска читать нечего), а `require` шёл штатным загрузчиком Lua — то есть по
// package.path, то есть по НАСТОЯЩЕМУ диску. В редакторе и при запуске из папки
// проекта всё работало, потому что файлы там действительно лежат; в собранной
// игре первый же `require "blocks"` падал с «module not found», и игра не
// стартовала вовсе.
//
// Заметить это по коду было почти нельзя: обе половины по отдельности
// правильны, и расходятся они только там, где файлов на диске нет. Поэтому
// поиск модулей теперь идёт тем же путём, что и всё остальное чтение игры, —
// через vfs, который сам решает, пакет это или диск.
void ScriptEngine::RegisterModuleLoader() {
    sol::table searchers = m_lua["package"]["searchers"];
    // Своим искателем ЗАМЕНЯЕМ штатный поиск по package.path (второй в списке):
    // держать оба значило бы иметь два ответа на вопрос «где лежит модуль» —
    // и в собранной игре они дают разное.
    searchers[2] = [this](const std::string& name) -> sol::object {
        // "world.gen" -> "world/gen": точки в имени модуля — это каталоги.
        std::string rel = name;
        std::replace(rel.begin(), rel.end(), '.', '/');

        std::string tried;
        for (const std::string& dir : m_scriptSearchPaths) {
            const std::string candidates[] = {dir + rel + ".lua", dir + rel + "/init.lua"};
            for (const std::string& path : candidates) {
                std::string source;
                if (!sage::assets::vfs::ReadText(path, source)) {
                    tried += "\n\tнет файла '" + path + "'";
                    continue;
                }
                // Имя куска с '@' — чтобы ошибки внутри модуля ссылались на его
                // файл и строку, а не на «[string \"...\"]».
                sol::load_result chunk = m_lua.load(source, "@" + path);
                if (!chunk.valid()) {
                    sol::error err = chunk;
                    // Синтаксическая ошибка в модуле — это ошибка, а не «модуля
                    // нет»: вернув её строкой, мы покажем человеку причину, а не
                    // список мест, где не нашли.
                    return sol::make_object(m_lua, std::string("\n\t") + err.what());
                }
                return sol::make_object(m_lua, chunk.get<sol::protected_function>());
            }
        }
        if (tried.empty()) tried = "\n\tпути поиска модулей не заданы (AddScriptSearchPath)";
        return sol::make_object(m_lua, tried);
    };
}

void ScriptEngine::AddScriptSearchPath(const std::string& dir) {
    if (dir.empty()) return;
    std::string pattern = dir;
    if (pattern.back() != '/' && pattern.back() != '\\') pattern += '/';
    m_scriptSearchPaths.push_back(pattern);
    // package.path остаётся заполненным ради сообщений об ошибках и чужого
    // кода, который на него смотрит; сам поиск идёт искателем выше.
    std::string entry = pattern + "?.lua;" + pattern + "?/init.lua";
    std::string current = m_lua["package"]["path"];
    m_lua["package"]["path"] = current.empty() ? entry : current + ";" + entry;
}

// Таблица модуля sage.<name>, создаваемая по требованию. get_or_create, а не
// присваивание: модули заполняются из разных Register*-методов, и второй из них
// не должен затирать то, что положил первый.
sol::table ScriptEngine::Module(const char* name) {
    sol::table root = m_lua["sage"].get_or_create<sol::table>();
    return root[name].get_or_create<sol::table>();
}

void ScriptEngine::RegisterEngineApi() {
    // Области API — модули с зависимостями (sage/scripting/ScriptModules.h), а
    // не цепочка вызовов: порядок записан в Requires, сбой одной области не
    // оставляет игру без скриптов, а свои модули игры и плагинов ставятся тем
    // же установщиком следом за встроенными. Порядок записи — прежний, и
    // зависимости смотрят только назад, так что ставится всё как раньше.
    using sage::scripting::ScriptModule;
    using sage::scripting::ScriptModuleContext;
    auto mod = [this](const char* name, const char* summary, std::vector<std::string> deps,
                      bool optional, void (ScriptEngine::*fn)()) {
        return ScriptModule{name, summary, std::move(deps), optional,
                            [this, fn](ScriptModuleContext&) { (this->*fn)(); }};
    };
    const std::vector<ScriptModule> builtins = {
        // Типы, на которых стоит всё остальное, выключить нельзя.
        mod("math", "Vec2/Vec3/Vec4/Quat, Transform", {}, false, &ScriptEngine::RegisterMathTypes),
        mod("components", "типы компонентов ECS", {"math"}, false, &ScriptEngine::RegisterComponentTypes),
        mod("ui", "элементы интерфейса, sage.ui", {"components"}, false, &ScriptEngine::RegisterUIApi),
        mod("tween", "Ease, sage.tween", {"math"}, true, &ScriptEngine::RegisterTweenApi),
        mod("anim", "sage.anim, sage.ik", {"components"}, true, &ScriptEngine::RegisterAnimationApi),
        mod("object", "GameObject и доступ к компонентам", {"components", "ui"}, false,
            &ScriptEngine::RegisterGameObject),
        mod("scene", "log, Spawn/Find/Destroy", {"object"}, false, &ScriptEngine::RegisterSceneApi),
        mod("mesh", "меш объекта: примитивы и модели", {"object"}, true, &ScriptEngine::RegisterMeshApi),
        mod("procedural", "шумы, формулы, меш/материал/текстура кодом", {"object"}, true,
            &ScriptEngine::RegisterProceduralApi),
        mod("procgen", "процедурная генерация в стиле SAGE: perlin, noise{}, mesh(), material()",
            {"procedural", "mathx"}, true, &ScriptEngine::RegisterProcGenApi),
        mod("input", "действия и клавиши", {"math"}, true, &ScriptEngine::RegisterInputApi),
        mod("camera", "камера сцены", {"math"}, true, &ScriptEngine::RegisterCameraApi),
        mod("particles", "частицы", {"object"}, true, &ScriptEngine::RegisterParticleApi),
        mod("billboards", "спрайты-билборды", {"math"}, true, &ScriptEngine::RegisterBillboardApi),
        mod("audio", "звук и музыка", {"object"}, true, &ScriptEngine::RegisterAudioApi),
        mod("save", "сохранение прогресса", {}, true, &ScriptEngine::RegisterSaveApi),
        mod("user_folder", "пользовательские папки игры: скины, музыка, моды", {}, true,
            &ScriptEngine::RegisterUserFolderApi),
        mod("display", "окно игры: полный экран", {}, true, &ScriptEngine::RegisterDisplayApi),
        mod("timers", "Schedule/Repeat, корутины", {}, false, &ScriptEngine::RegisterTimerApi),
        mod("messaging", "SendMessage/Broadcast", {"object"}, true, &ScriptEngine::RegisterMessagingApi),
        mod("args", "параметры запуска", {}, true, &ScriptEngine::RegisterLaunchArgsApi),
        mod("game", "сцены, пауза, время, выход", {}, false, &ScriptEngine::RegisterGameFlowApi),
        mod("mathx", "Lerp/Clamp и прочие помощники", {"math"}, false, &ScriptEngine::RegisterMathHelpers),
        mod("lighting", "освещение и окружение", {"components"}, true, &ScriptEngine::RegisterLightingApi),
        mod("post", "эффекты экрана во время игры", {}, true, &ScriptEngine::RegisterPostApi),
        mod("physics", "скорость, гравитация, лучи", {"object"}, true, &ScriptEngine::RegisterPhysicsApi),
        mod("events", "sage.events: шина событий", {}, false, &ScriptEngine::RegisterEventsApi),
        mod("uikit", "интерфейс в стиле SAGE: ui.screen{}, ui.button{}, ui.text{}", {"scene", "events"}, true,
            &ScriptEngine::RegisterUIKitApi),
        mod("vars", "публичные переменные объектов", {"object"}, true, &ScriptEngine::RegisterVarsApi),
        mod("rt", "съёмка сцены в картинку", {"object"}, true, &ScriptEngine::RegisterRenderTextureApi),
        mod("net", "мультиплеер", {}, true, &ScriptEngine::RegisterNetApi),
        mod("ai", "SAGE AI: задачи, экземпляры ИИ, операции", {"object"}, true,
            &ScriptEngine::RegisterAiApi),
        mod("tasks", "фоновые задачи скриптов в своих потоках", {}, true, &ScriptEngine::RegisterTasksApi),
        mod("profile", "профилировщик кадра: участки, время CPU/GPU, память", {}, true,
            &ScriptEngine::RegisterProfileApi),
    };
    ScriptModuleContext ctx{m_lua, this, nullptr};
    // Не последний хозяин: модулю нового API (Requires = {"Scene"}) ещё
    // придёт бэкенд — он и скажет «нет модуля», если тот так и не появится.
    sage::scripting::InstallScriptModules(ctx, builtins, /*withRegistry=*/true, /*final=*/false);
    // Функции, зарегистрированные для всех языков (игра, плагин, новые
    // системы движка), — до коротких имён: их модули тоже получают короткое имя.
    BindPortableApi();
    // Короткие имена — ПОСЛЕДНИМИ: они раздают псевдонимы уже собранным модулям.
    RegisterShortNames();
}

void ScriptEngine::BindPortableApi() {
    for (const sage::scripting::PortableFunction& f : sage::scripting::PortableFunctions()) {
        sol::table table = f.Meta.Module.empty() ? sol::table(m_lua.globals()) : Module(f.Meta.Module.c_str());
        // Имя, уже занятое Lua-привязкой движка, не перебивается: каталог
        // сообщил о конфликте при регистрации, а работающий скрипт не должен
        // молча получить другую функцию.
        if (table[f.Meta.Name].valid()) continue;
        f.BindLua(table, f.Meta.Name);
        if (f.Invoke) m_api.Set(f.Meta.Qualified, f.Invoke, f.Meta.Aliases);
    }
}

// ============================================================================
//  КОРОТКОЕ ИМЯ МОДУЛЯ: game.Quit() вместо sage.game.Quit()
//
//  ЗАЧЕМ. «sage.» перед каждым вызовом — это четыре лишних знака в строке,
//  которую пишут десятки раз на файл, и ноль сведений: в скрипте ДЛЯ ЭТОГО
//  движка другого «game» взяться неоткуда. Приставка нужна была для другого —
//  чтобы разложить по областям бывшую плоскую кучу из 126 глобальных имён (см.
//  docs/scripting.md). Область при коротком имени никуда не девается:
//  game.Quit() читается так же однозначно, как sage.game.Quit(), — потому что
//  область по-прежнему названа.
//
//  ЭТО ПСЕВДОНИМ, А НЕ КОПИЯ. В глобальные кладётся ТА ЖЕ таблица, поэтому
//  game.Quit == sage.game.Quit буквально, и дописанная в модуль функция
//  появляется под обоими именами сразу. Копия разъехалась бы на первой правке.
//
//  ЗАНЯТОЕ ИМЯ НЕ ТРОГАЕМ — и это главное правило здесь. Скрипт игры имеет
//  полное право объявить свою `scene` или `save`; молча подменить её движком
//  значит сломать работающую игру ради удобства письма. Занято — остаётся
//  только длинное имя, и это честный размен.
//
//  МОДУЛЬ `math` — ОСОБЫЙ СЛУЧАЙ и единственное исключение. Глобальный `math` в
//  Lua занят стандартной библиотекой, и подменить его целиком значит отобрать у
//  игры math.floor, math.random и всё остальное. Поэтому функции движка
//  ДОПИСЫВАЮТСЯ в стандартную таблицу: math.Lerp и math.floor живут рядом.
//  Имена не сталкиваются по написанию — движок называет свои с большой буквы,
//  стандартная библиотека свои с маленькой, — но проверка всё равно стоит:
//  правило «занятое не трогаем» не должно зависеть от соглашения об именах.
// ============================================================================
void ScriptEngine::RegisterShortNames() {
    sol::table root = m_lua["sage"].get_or_create<sol::table>();
    for (const auto& pair : root) {
        const sol::object key = pair.first;
        const sol::object value = pair.second;
        if (key.get_type() != sol::type::string || value.get_type() != sol::type::table) continue;
        const std::string name = key.as<std::string>();

        sol::object existing = m_lua[name];
        if (name == "math") {
            // Дописываем в стандартную таблицу, а не заменяем её.
            sol::table std_math = m_lua["math"];
            for (const auto& fn : value.as<sol::table>()) {
                if (fn.first.get_type() != sol::type::string) continue;
                const std::string fnName = fn.first.as<std::string>();
                if (std_math[fnName].valid()) continue;   // занято — не трогаем
                std_math[fnName] = fn.second;
            }
            continue;
        }
        if (existing.valid()) continue;   // имя занято — остаётся длинное
        m_lua[name] = value;
    }
}

namespace {

// Время последней правки файла скрипта. 0 — файла на диске нет: так бывает в
// собранной игре (скрипты лежат в .sagepak) и у скрипта, который только что
// удалили. И то и другое — не повод перезагружать.
long long ScriptFileStamp(const std::string& ref) {
    std::error_code ec;
    const auto disk = sage::PathFromUtf8(sage::AssetDatabase::Instance().LocatePath(ref));
    const auto when = std::filesystem::last_write_time(disk, ec);
    if (ec) return 0;
    const auto bytes = std::filesystem::file_size(disk, ec);
    if (ec) return 0;
    // Быстрые сохранения могут иметь одинаковое время на диске.
    const auto stamp = static_cast<uint64_t>(when.time_since_epoch().count());
    const auto signature = stamp ^ (static_cast<uint64_t>(bytes) * 0x9e3779b97f4a7c15ULL);
    return static_cast<long long>((signature & 0x7fffffffffffffffULL) | 1);
}

} // namespace

void ScriptEngine::AttachScript(GameObject object, const std::string& scriptPath) {
    sol::environment env(m_lua, sol::create, m_lua.globals());

    // Текст скрипта берётся через vfs: в собранной игре .lua лежат в пакете.
    // Имя файла передаётся вторым аргументом, чтобы ошибки Lua по-прежнему
    // ссылались на «assets/scripts/hero.lua:12», а не на «string:12» — без
    // этого любая ошибка в скрипте становится неотлаживаемой.
    std::string source;
    if (!sage::assets::vfs::ReadText(scriptPath, source)) {
        throw std::runtime_error("Скрипт не найден: " + scriptPath);
    }

    // `self` — СВОЯ сущность, видна во всём файле скрипта.
    //
    // До сих пор её приносил только аргумент хука: OnUpdate(entity, dt). Для
    // самого хука это удобно, а для всего остального — нет. Функция, вынесенная
    // из OnUpdate (а её выносят сразу же, как только тело перерастает десять
    // строк), своей сущности не видела вовсе: её приходилось протаскивать
    // аргументом через каждый вызов или запоминать в OnStart в свою переменную.
    // Оба способа — обход того, что движок и так знает.
    //
    // Ставится ДО выполнения файла: код верхнего уровня (а это и есть «настроил
    // и забыл») тоже вправе спросить, к кому его привязали.
    //
    // Аргумент хуков НИКУДА НЕ ДЕВАЕТСЯ: на нём написаны все существующие
    // скрипты, и это тот же самый объект — self == entity внутри хука.
    //
    // В ОКРУЖЕНИИ скрипта, а не в глобальных: у каждого скрипта свой env (см.
    // sol::environment выше), и глобальный `self` означал бы, что два скрипта в
    // одной сцене видят одну и ту же чужую сущность — ту, что привязали позже.
    sol::object entityRef = sol::make_object(m_lua, object);
    env["self"] = entityRef;

    auto result = m_lua.script(source, env, sol::script_pass_on_error, "@" + scriptPath);
    if (!result.valid()) {
        sol::error err = result;
        throw std::runtime_error("Ошибка загрузки скрипта " + scriptPath + ": " + err.what());
    }

    sol::protected_function updateFn = env["OnUpdate"];
    // OnUpdate необязателен для объектных скриптов, которые всё делают в
    // OnStart или через StartCoroutine/Schedule — раньше это было required,
    // что мешало писать скрипты "разово настроил и забыл".

    // OnMessage(entity, name, data) — необязательный хук: если объявлен, скрипт
    // может принимать сообщения от других скриптов (SendMessage/Broadcast).
    sol::protected_function messageFn = env["OnMessage"];

    // Userdata сущности создан выше, один раз — все дальнейшие вызовы хуков
    // передают его же (см. комментарий у ScriptInstance::EntityRef).
    sol::protected_function startFn = env["OnStart"];
    if (startFn.valid()) {
        auto startResult = startFn(entityRef);
        if (!startResult.valid()) {
            sol::error err = startResult;
            LOG_ERROR("ScriptEngine") << "Ошибка в OnStart (" << scriptPath << "): " << err.what();
        }
    }

    // Повторная привязка ТОГО ЖЕ скрипта к ТОЙ ЖЕ сущности ЗАМЕНЯЕТ прежний
    // экземпляр, а не добавляет второй.
    //
    // Два экземпляра одного скрипта на одном объекте — это всегда ошибка
    // вызывающего (в сцене у сущности ровно один ScriptComponent), но
    // проявляется она мерзко: OnUpdate зовётся дважды за кадр, объект движется
    // вдвое быстрее, счётчики растут вдвое. Ищут такое где угодно — в физике, в
    // дельте времени, в самой формуле, — только не в числе привязок. Замена
    // заодно даёт естественный смысл «перепривязать» для перезагрузки скрипта
    // после правки файла: OnStart выполнится заново, старое состояние уйдёт.
    for (ScriptInstance& existing : m_instances) {
        if (!existing.HasObject || existing.Path != scriptPath) continue;
        if (existing.Object.Entity() != object.Entity()) continue;
        existing.Env = std::move(env);
        existing.UpdateFn = std::move(updateFn);
        existing.MessageFn = std::move(messageFn);
        existing.FixedUpdateFn = existing.Env["OnFixedUpdate"];
        existing.LateUpdateFn = existing.Env["OnLateUpdate"];
        existing.EntityRef = std::move(entityRef);
        existing.Object = object;
        existing.UpdateErrors = 0;
        existing.UpdateDisabled = false;
        existing.Stamp = ScriptFileStamp(scriptPath);
        return;
    }

    m_instances.push_back({ object, /*HasObject=*/true, std::move(env), std::move(updateFn),
                            std::move(messageFn), std::move(entityRef), scriptPath });
    m_instances.back().FixedUpdateFn = m_instances.back().Env["OnFixedUpdate"];
    m_instances.back().LateUpdateFn = m_instances.back().Env["OnLateUpdate"];
    m_instances.back().Stamp = ScriptFileStamp(scriptPath);
}

void ScriptEngine::RunScript(const std::string& scriptPath) {
    sol::environment env(m_lua, sol::create, m_lua.globals());

    // Текст скрипта берётся через vfs: в собранной игре .lua лежат в пакете.
    // Имя файла передаётся вторым аргументом, чтобы ошибки Lua по-прежнему
    // ссылались на «assets/scripts/hero.lua:12», а не на «string:12» — без
    // этого любая ошибка в скрипте становится неотлаживаемой.
    std::string source;
    if (!sage::assets::vfs::ReadText(scriptPath, source)) {
        throw std::runtime_error("Скрипт не найден: " + scriptPath);
    }
    auto result = m_lua.script(source, env, sol::script_pass_on_error, "@" + scriptPath);
    if (!result.valid()) {
        sol::error err = result;
        throw std::runtime_error("Ошибка загрузки скрипта " + scriptPath + ": " + err.what());
    }

    sol::protected_function updateFn = env["OnUpdate"];

    sol::protected_function startFn = env["OnStart"];
    if (startFn.valid()) {
        auto startResult = startFn();
        if (!startResult.valid()) {
            sol::error err = startResult;
            LOG_ERROR("ScriptEngine") << "Ошибка в OnStart (" << scriptPath << "): " << err.what();
        }
    }

    m_instances.push_back({ GameObject{}, /*HasObject=*/false, std::move(env), std::move(updateFn),
                            sol::protected_function{}, sol::object{}, scriptPath });
    m_instances.back().FixedUpdateFn = m_instances.back().Env["OnFixedUpdate"];
    m_instances.back().LateUpdateFn = m_instances.back().Env["OnLateUpdate"];
    m_instances.back().Stamp = ScriptFileStamp(scriptPath);
}

int ScriptEngine::ReloadChangedScripts() {
    // В собранной игре скрипты живут в .sagepak: файлов на диске нет, править
    // их некому, и обходить список каждый кадр незачем.
    if (sage::assets::vfs::Mounted()) return 0;

    // Сначала СПИСОК того, что перечитывать, и только потом сама перезагрузка.
    // OnStart перезагруженного скрипта может спавнить объекты и привязывать к
    // ним скрипты, то есть дописывать m_instances, — а это реаллокация, после
    // которой ссылка на элемент указывает в никуда.
    std::vector<size_t> stale;
    for (size_t i = 0; i < m_instances.size(); ++i) {
        ScriptInstance& inst = m_instances[i];
        const long long now = ScriptFileStamp(inst.Path);
        if (now == 0 || now == inst.Stamp) continue;
        // Штамп запоминается СРАЗУ, до попытки: скрипт с опечаткой иначе
        // пересобирался бы каждый кадр и писал бы одну и ту же ошибку
        // шестьдесят раз в секунду, пока её не исправят.
        inst.Stamp = now;
        stale.push_back(i);
    }
    if (stale.empty()) return 0;

    int reloaded = 0;
    for (size_t index : stale) {
        if (index >= m_instances.size()) continue;   // сущность успела умереть
        const std::string path = m_instances[index].Path;
        const bool hasObject = m_instances[index].HasObject;
        if (hasObject && !m_instances[index].Object.Valid()) continue;
        const sol::object entityRef = m_instances[index].EntityRef;

        std::string source;
        if (!sage::assets::vfs::ReadText(path, source)) {
            LOG_WARN("ScriptEngine") << "Скрипт пропал при перезагрузке: " << path;
            continue;
        }

        // Собираем в НОВОЕ окружение и подменяем только при успехе — ровно тот
        // же порядок, что у шейдеров: недописанная строка не имеет права
        // выключить то, что уже работало.
        sol::environment env(m_lua, sol::create, m_lua.globals());
        if (hasObject) env["self"] = entityRef;
        auto result = m_lua.script(source, env, sol::script_pass_on_error, "@" + path);
        if (!result.valid()) {
            sol::error err = result;
            LOG_ERROR("ScriptEngine") << "Правка скрипта не собралась, оставляю прежний ("
                                      << path << "): " << err.what();
            continue;
        }

        if (index >= m_instances.size()) continue;
        ScriptInstance& inst = m_instances[index];
        inst.Env = std::move(env);
        inst.UpdateFn = inst.Env["OnUpdate"];
        inst.MessageFn = inst.Env["OnMessage"];
        inst.FixedUpdateFn = inst.Env["OnFixedUpdate"];
        inst.LateUpdateFn = inst.Env["OnLateUpdate"];
        // Счётчик падений сбрасывается: старый код мог быть погашен за ошибки,
        // а новый — и правился ради того, чтобы их не было.
        inst.UpdateErrors = 0;
        inst.UpdateDisabled = false;

        // OnStart — ПОСЛЕДНИМ и по КОПИЯМ: он может дописать m_instances, и
        // ссылка inst после него недействительна.
        sol::protected_function startFn = inst.Env["OnStart"];
        ++reloaded;
        LOG_INFO("ScriptEngine") << "Скрипт перечитан: " << path
                                 << " (состояние скрипта сброшено, OnStart выполнен заново)";
        if (!startFn.valid()) continue;
        auto startResult = hasObject ? startFn(entityRef) : startFn();
        if (!startResult.valid()) {
            sol::error err = startResult;
            LOG_ERROR("ScriptEngine") << "Ошибка в OnStart после перезагрузки (" << path
                                      << "): " << err.what();
        }
    }
    return reloaded;
}

void ScriptEngine::DispatchMessage(int targetId, const std::string& name, sol::object data) {
    // Ограничение глубины: OnMessage может сам слать сообщения — цикл из двух
    // обработчиков, пересылающих друг другу, дал бы неограниченную рекурсию и
    // переполнение C++-стека (краш всего движка из-за ошибки в скрипте).
    constexpr int kMaxMessageDepth = 16;
    if (m_messageDepth >= kMaxMessageDepth) {
        LOG_ERROR("ScriptEngine") << "SendMessage/Broadcast: превышена глубина вложенной рассылки ("
                                  << kMaxMessageDepth << ") на сообщении '" << name
                                  << "' — вероятен цикл OnMessage-обработчиков, рассылка оборвана";
        return;
    }
    ++m_messageDepth;
    struct RestoreDepth {
        int& Depth;
        ~RestoreDepth() { --Depth; }
    } restoreDepth{m_messageDepth};

    // Собираем цели ДО вызова обработчиков: обработчик может сам слать сообщения,
    // спавнить или уничтожать объекты — любое из этого способно реаллоцировать
    // m_instances и оборвать итератор. Снимок (объект + КОПИЯ обработчика, дешёвая
    // ссылка на тот же Lua-объект) к такой мутации иммунен. targetId < 0 — всем.
    struct Target { GameObject Object; sol::object Ref; sol::protected_function Fn; };
    std::vector<Target> targets;
    for (auto& inst : m_instances) {
        if (!inst.HasObject || !inst.Object.Valid()) continue;
        if (!inst.MessageFn.valid()) continue;
        if (targetId >= 0 && inst.Object.Id() != targetId) continue;
        targets.push_back({ inst.Object, inst.EntityRef, inst.MessageFn });
    }
    for (auto& t : targets) {
        if (!t.Object.Valid()) continue; // мог быть уничтожен предыдущим обработчиком в этой рассылке
        auto result = t.Fn(t.Ref, name, data);
        if (!result.valid()) {
            sol::error err = result;
            std::string who = t.Object.Valid() ? t.Object.Name() : std::string("?");
            LOG_ERROR("ScriptEngine") << "Ошибка в OnMessage (" << who << "): " << err.what();
        }
    }

    // Скрипты объектов ведёт система скриптинга — до них сообщение доходит
    // мостом (см. ScriptEngine::SetMessageSink). Без этого кнопка интерфейса
    // перестала бы звать дверь ровно в тот момент, когда поведение объектов
    // переехало в новую систему, — и молча.
    if (m_messageSink) m_messageSink(targetId, name, data);

}

// Игра закрывается: последний вызов, который скрипты ещё увидят.
//
// Обработчик ищется в окружении скрипта здесь, а не запоминается при привязке:
// он зовётся один раз за всю жизнь движка, и держать ради этого поле в каждом
// экземпляре — плата за каждый скрипт ради того, что случится однажды.
//
// Ошибка внутри OnQuit НЕ мешает выходу: игра уже закрывается, и падать на
// прощание — худшее, что можно сделать. Сообщаем и идём дальше.
void ScriptEngine::DispatchQuit() {
    if (!m_quitDispatched) DispatchEvent("quit");
    if (m_quitDispatched) return;
    m_quitDispatched = true;

    for (ScriptInstance& inst : m_instances) {
        sol::protected_function quitFn = inst.Env["OnQuit"];
        if (!quitFn.valid()) continue;
        // Сущность могла умереть раньше выхода — уровневым скриптам её и так
        // не передают, а объектному вместо мёртвой ссылки не передаём ничего.
        const bool alive = inst.HasObject && inst.Object.Valid();
        auto result = alive ? quitFn(inst.EntityRef) : quitFn();
        if (!result.valid()) {
            sol::error err = result;
            LOG_ERROR("ScriptEngine") << "Ошибка в OnQuit (" << inst.Path << "): " << err.what();
        }
    }
    // И скриптам объектов тоже: для игры с сохранением выход — последнее место,
    // где прогресс ещё можно записать.
    if (m_quitSink) m_quitSink();
}

// Сколько раз подряд OnUpdate может упасть, прежде чем движок перестанет его
// звать. Три, а не один: разовая ошибка бывает от переходного состояния (объект
// ещё не создан, цель ещё не найдена), и гасить скрипт из-за одного кадра —
// перебор. Но три раза подряд — это уже не случайность, а сломанный скрипт, и
// звать его ещё пятьдесят семь раз за эту же секунду незачем.
//
// ПОЧЕМУ ВООБЩЕ ГАСИМ. Ошибка в OnUpdate повторяется каждый кадр. Одна опечатка
// давала три с половиной тысячи одинаковых строк в минуту: консоль редактора
// переставала быть читаемой, и найти в этом потоке вторую ошибку было нельзя.
// Само сообщение при этом печатается ОДИН раз — повторы ничего не добавляют.
static constexpr int kMaxUpdateErrors = 3;

void ScriptEngine::UpdateAll(float deltaTime) {
    if (m_billboards) m_billboards->Update(deltaTime);
    for (auto& instance : m_instances) {
        // Объект уничтожен через DestroyObject() — сущность больше не валидна.
        if (instance.HasObject && !instance.Object.Valid()) continue;
        if (!instance.UpdateFn.valid()) continue; // скрипт без OnUpdate — легитимно (см. AttachScript)
        if (instance.UpdateDisabled) continue;    // погашен после серии ошибок

        // Объектные скрипты получают entity первым аргументом, уровневые — нет.
        // EntityRef — кэшированный userdata (см. ScriptInstance): без него sol2
        // аллоцировал бы новый объект на каждый скрипт каждый кадр.
        auto result = instance.HasObject ? instance.UpdateFn(instance.EntityRef, deltaTime)
                                         : instance.UpdateFn(deltaTime);
        if (!result.valid()) {
            sol::error err = result;
            std::string who = (instance.HasObject && instance.Object.Valid()) ? instance.Object.Name() : instance.Path;
            ++instance.UpdateErrors;
            // Печатаем ПЕРВУЮ ошибку целиком — в ней стек и номер строки.
            if (instance.UpdateErrors == 1) {
                LOG_ERROR("ScriptEngine") << "Ошибка в OnUpdate (" << who << "): " << err.what();
            }
            if (instance.UpdateErrors >= kMaxUpdateErrors) {
                instance.UpdateDisabled = true;
                LOG_ERROR("ScriptEngine")
                    << "OnUpdate скрипта " << instance.Path << " отключён после "
                    << instance.UpdateErrors
                    << " ошибок подряд — исправьте скрипт и перезапустите игру";
            }
        } else {
            // Кадр без ошибки обнуляет счётчик: скрипт, споткнувшийся один раз
            // на переходном состоянии, не должен копить путь к отключению
            // через всю сессию.
            instance.UpdateErrors = 0;
        }
    }

    // Убираем экземпляры с уничтоженным Object одним проходом ПОСЛЕ основного
    // цикла — как и ниже для таймеров/корутин, чтобы не мутировать m_instances
    // во время его же итерации (в т.ч. если DestroyObject был вызван изнутри
    // самого OnUpdate этого же экземпляра).
    m_instances.erase(
        std::remove_if(m_instances.begin(), m_instances.end(),
            [](const ScriptInstance& i) { return i.HasObject && !i.Object.Valid(); }),
        m_instances.end());

    CallHook(&ScriptInstance::LateUpdateFn, deltaTime);

    UpdateTimers(deltaTime);
    UpdateCoroutines(deltaTime);
    // Задачи ИИ — после скриптов кадра: задача, запущенная из OnUpdate, делает
    // первый шаг в этом же кадре, а не в следующем.
    if (m_ai) {
        UpdateAiAgents();
        m_ai->Tick(deltaTime);
    }
    // События сети — в ТОМ ЖЕ кадре, в котором пришли. Отложи их до следующего,
    // и ответ на команду игрока опаздывал бы на кадр на ровном месте.
    DispatchNetEvents();
}

// OnFixedUpdate: постоянный шаг с накоплением остатка. Потолок в восемь шагов
// не даёт тяжёлому кадру утянуть кадр следующий — иначе просадка нарастает
// сама себя.
void ScriptEngine::UpdateFixed(float deltaTime) {
    m_fixedAccum += deltaTime;
    const float cap = m_fixedStep * 8.0f;
    if (m_fixedAccum > cap) m_fixedAccum = cap;
    while (m_fixedAccum >= m_fixedStep) {
        CallHook(&ScriptInstance::FixedUpdateFn, m_fixedStep);
        EmitVisualFixedStep(m_fixedStep);
        m_fixedAccum -= m_fixedStep;
    }
}

void ScriptEngine::CallHook(sol::protected_function ScriptInstance::*hook, float dt) {
    for (auto& instance : m_instances) {
        if (instance.HasObject && !instance.Object.Valid()) continue;
        sol::protected_function& fn = instance.*hook;
        if (!fn.valid()) continue;
        auto r = instance.HasObject ? fn(instance.EntityRef, dt) : fn(dt);
        if (r.valid()) continue;
        const sol::error err = r;
        LOG_ERROR("ScriptEngine") << "Ошибка в хуке (" << instance.Path << "): " << err.what();
        fn = sol::protected_function{};   // гасим, чтобы не залить лог за кадр
    }
}

void ScriptEngine::UpdateTimers(float dt) {
    // Индекс, а не диапазон/итератор: колбэк таймера может сам вызвать
    // Schedule/Repeat (см. ниже), чей push_back способен реаллоцировать
    // m_scheduled — любой ранее взятый итератор/ссылка внутрь вектора после
    // этого висячий (undefined behavior). Индекс остаётся корректным для уже
    // пройденных и текущего элемента (до конца этой функции ничего не
    // удаляется поэлементно, только один проход erase-remove в самом конце).
    //
    // Сам колбэк ПЕРЕД вызовом копируем в локальную переменную, а не вызываем
    // прямо "m_scheduled[i].Fn()": sol2 после resume пишет результат обратно
    // в себя (в "this"), и если бы этот "this" жил внутри вектора, реаллокация
    // ВНУТРИ самого вызова (из-за вложенного Schedule/Repeat) оборвала бы его
    // раньше, чем вызов успеет завершиться — copy sol::protected_function
    // дешёвый (просто ссылка на тот же Lua-объект), поэтому это не накладно.
    //
    // Границу цикла ФИКСИРУЕМ до прохода: таймер, созданный колбэком ВНУТРИ
    // этого же прохода (Schedule из тела таймера), не должен тикать в текущем
    // кадре — иначе он теряет один dt и срабатывает на кадр раньше срока.
    const size_t scheduledAtFrameStart = m_scheduled.size();
    for (size_t i = 0; i < scheduledAtFrameStart; ++i) {
        if (m_scheduled[i].Cancelled) continue;
        m_scheduled[i].TimeLeft -= dt;
        if (m_scheduled[i].TimeLeft > 0.0f) continue;

        int id = m_scheduled[i].Id;
        sol::protected_function fn = m_scheduled[i].Fn;

        auto result = fn();
        if (!result.valid()) {
            sol::error err = result;
            // Тот же довод, что и у OnUpdate: повторяющийся таймер с ошибкой в
            // теле — это поток одинаковых строк с частотой своего интервала.
            ++m_scheduled[i].Errors;
            if (m_scheduled[i].Errors == 1) {
                LOG_ERROR("ScriptEngine") << "Ошибка в таймере (id " << id << "): " << err.what();
            }
            if (m_scheduled[i].Errors >= kMaxUpdateErrors) {
                LOG_ERROR("ScriptEngine") << "Таймер (id " << id << ") отменён после "
                                          << m_scheduled[i].Errors << " ошибок подряд";
                m_scheduled[i].Cancelled = true;
                continue;
            }
        } else {
            m_scheduled[i].Errors = 0;
        }

        // m_scheduled могла реаллоцироваться внутри fn() — обращаемся к
        // элементу заново по тому же индексу, не через старую ссылку.
        if (m_scheduled[i].Repeating) {
            m_scheduled[i].TimeLeft += m_scheduled[i].Interval; // "+=", не "=", чтобы не копить дрейф при просадках FPS
        } else {
            m_scheduled[i].Cancelled = true; // одноразовый — гасим после первого срабатывания
        }
    }

    // Чистим отменённые/сработавшие одноразовые вызовы одним проходом за кадр
    m_scheduled.erase(
        std::remove_if(m_scheduled.begin(), m_scheduled.end(), [](const ScheduledCall& c) { return c.Cancelled; }),
        m_scheduled.end());
}

void ScriptEngine::UpdateCoroutines(float dt) {
    // Индекс, а не итератор — по той же причине, что и в UpdateTimers: тело
    // корутины может само вызвать StartCoroutine, чей push_back способен
    // реаллоцировать m_coroutines. Резюмируем ЛОКАЛЬНУЮ КОПИЮ sol::coroutine
    // (дешёвая операция — копирует лишь ссылку на тот же Lua-поток), а не
    // объект, живущий прямо в векторе: sol2 после lua_resume пишет статус
    // обратно в себя (в "this"), и если бы "this" был указателем внутрь
    // вектора, реаллокация ВНУТРИ самого вызова оборвала бы его раньше, чем
    // вызов успеет завершиться. Индекс остаётся корректным после реаллокации
    // (erase здесь — только для текущего/уже пройденных элементов).
    // ДВА ПРАВИЛА, И ОБА КУПЛЕНЫ ДОРОГО.
    //
    // 1. КОРУТИНЫ ХРАНЯТСЯ ЧЕРЕЗ УКАЗАТЕЛЬ (см. m_coroutines), а не по
    //    значению. CoroutineInstance владеет двумя объектами sol2 —
    //    sol::coroutine и sol::thread, — и любое ПЕРЕМЕЩЕНИЕ такой структуры
    //    внутри вектора (удаление соседа, реаллокация) переставляет ссылки на
    //    Lua-поток. На практике это выглядело так: одна корутина упала с
    //    ошибкой, её сняли — и СЛЕДУЮЩАЯ при первом же резюме получала «cannot
    //    resume dead coroutine» и молча умирала навсегда. В игре это читается
    //    как «катсцена иногда не доигрывает», и найти концы почти невозможно:
    //    ошибка видна у одной корутины, а перестаёт работать другая.
    //    С указателем сами объекты sol2 не двигаются никогда.
    //
    // 2. ПОМЕТИТЬ И СМЕСТИ, а не «удалить по месту».
    //
    //    Отработавшая или упавшая корутина раньше удалялась ПРЯМО В ЦИКЛЕ
    //    (erase(begin + i); continue), то есть индексы ехали под ногами у
    //    обхода. Здесь тот же приём, что уже применён к скриптам и таймерам
    //    выше: во время прохода ничего не удаляем, только помечаем, а чистим
    //    одним erase-remove после.
    for (size_t i = 0; i < m_coroutines.size(); ++i) {
        if (m_coroutines[i]->Dead) continue;
        m_coroutines[i]->WaitTime -= dt;
        if (m_coroutines[i]->WaitTime > 0.0f) continue;

        sol::coroutine co = m_coroutines[i]->Co;
        bool failed = false;
        std::string error;
        {
            // Результат вызова живёт в своей области видимости и разрушается
            // ДО того, как мы тронем вектор: он держит ссылку на стек того же
            // Lua-потока, и трогать вектор, пока он жив, — значит смешивать
            // два владения одним и тем же.
            auto result = co();
            if (!result.valid()) {
                sol::error err = result;
                error = err.what();
                failed = true;
            } else if (co.status() == sol::call_status::yielded) {
                // wait(seconds) вернул через yield время следующей паузы.
                // m_coroutines могла реаллоцироваться внутри co() — обращаемся к
                // элементу заново по тому же индексу, не через старую ссылку.
                const float nextWait = result.get<sol::optional<float>>().value_or(0.0f);
                m_coroutines[i]->Co = co;
                m_coroutines[i]->WaitTime = nextWait;
                continue;
            }
        }

        if (failed) LOG_ERROR("ScriptEngine") << "Ошибка в корутине: " << error;
        m_coroutines[i]->Dead = true; // доиграла или упала — снимем в конце прохода
    }

    m_coroutines.erase(
        std::remove_if(m_coroutines.begin(), m_coroutines.end(),
                       [](const std::shared_ptr<CoroutineInstance>& c) { return c->Dead; }),
        m_coroutines.end());
}
