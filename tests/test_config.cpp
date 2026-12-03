// Тесты EngineConfig: пресеты качества (значения и инварианты), env-пресет
// SAGE_QUALITY, сохранение/загрузка sage.cfg с пресетными значениями.
#include "TestFramework.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

#include <filesystem>
#include <fstream>

#include "sage/core/Config.h"
#include "sage/core/Paths.h"
#include "sage/core/Systems.h"
#include "sage/render/PostFX.h"
#include "sage/render/PbrShader.h"
#include "sage/render/PostProcessComponent.h"
#include "sage/scene/Scene.h"
#include "sage/scene/SceneSerializer.h"
#include "sage/ecs/RenderComponents.h"
#include <cstring>

using sage::EngineConfig;
using sage::QualityPreset;

TEST(Config_rejects_wrong_field_types_without_applying_partial_overrides) {
    const std::string path = "sage_config_wrong_type_test.cfg";
    {
        std::ofstream file(path);
        file << R"({"window":{"width":1920},"graphics":{"shadows":"enabled"}})";
    }
    EngineConfig config;
    config.Width = 1024;
    config.Shadows = false;
    CHECK_FALSE(config.LoadFile(path));
    CHECK_EQ(config.Width, 1024);
    CHECK_FALSE(config.Shadows);
    std::remove(path.c_str());
}

// Ресурсы движка ищутся рядом с БИНАРНИКОМ, а не в текущей папке. Это тот самый
// перекос, из-за которого SAGE Player нельзя было запустить откуда угодно:
// шейдеры лежали рядом с ним, а искал он их от CWD — и падал насмерть, стоило
// сменить папку (а он её меняет сам, уходя в проект).
TEST(Paths_engine_assets_are_found_next_to_the_binary_not_in_cwd) {
    namespace fs = std::filesystem;
    const fs::path exeDir = sage::ExecutableDir();
    CHECK_FALSE(exeDir.empty());
    CHECK_TRUE(fs::exists(exeDir));

    // Кладём файл рядом с бинарником и уходим в заведомо другую папку.
    const fs::path marker = exeDir / "sage_paths_probe.txt";
    { std::ofstream f(marker); f << "probe"; }
    std::error_code ec;
    const fs::path saved = fs::current_path(ec);
    const fs::path elsewhere = fs::temp_directory_path(ec);
    fs::current_path(elsewhere, ec);

    const std::string resolved = sage::EngineAssetPath("sage_paths_probe.txt");
    const bool found = fs::exists(resolved, ec);

    fs::current_path(saved, ec);
    fs::remove(marker, ec);

    CHECK_TRUE(found);
    // Именно РАЗРЕШИЛСЯ в абсолютный путь, а не «вернулся как был»: иначе тест
    // прошёл бы и на сломанной реализации, если запускать его из папки сборки.
    CHECK_TRUE(fs::path(resolved).is_absolute());

    // Чего рядом с бинарником нет — возвращается как есть, чтобы прежние
    // раскладки (ассеты в текущей папке) продолжали работать.
    CHECK_TRUE(sage::EngineAssetPath("no/such/engine/asset.bin") == "no/such/engine/asset.bin");
}

#if !defined(_WIN32)
// Быстрый доступ файлового диалога («Документы», «Загрузки») собирается не из
// «дом плюс английское имя»: на локализованной системе этих папок под такими
// именами НЕТ. Имена лежат в ~/.config/user-dirs.dirs, и читать надо их.
//
// Проверяем на подставном доме: сама ошибка «взяли английское имя» тихая —
// список просто оказывается наполовину пустым, и заметить это можно только
// на системе не с английской локалью.
TEST(Paths_user_folders_come_from_xdg_not_from_english_names) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path home = fs::temp_directory_path(ec) / "sage_xdg_home";
    fs::remove_all(home, ec);
    fs::create_directories(home / ".config", ec);
    fs::create_directories(home / "Документы", ec);
    fs::create_directories(home / "Загрузки", ec);
    // «Рабочий стол» НЕ создаём: он объявлен в user-dirs.dirs, но не существует —
    // такой пункт показывать нельзя, он ведёт в пустоту.
    {
        std::ofstream f(home / ".config" / "user-dirs.dirs");
        f << "# сгенерировано xdg-user-dirs\n"
          << "XDG_DESKTOP_DIR=\"$HOME/Рабочий стол\"\n"
          << "XDG_DOCUMENTS_DIR=\"$HOME/Документы\"\n"
          << "XDG_DOWNLOAD_DIR=\"$HOME/Загрузки\"\n";
    }

    const char* savedHome = std::getenv("HOME");
    const std::string restore = savedHome ? savedHome : "";
    setenv("HOME", home.string().c_str(), 1);

    const std::vector<sage::UserFolder> folders = sage::UserFolders();
    auto pathOf = [&](const char* label) -> fs::path {
        for (const sage::UserFolder& f : folders)
            if (std::strcmp(f.Label, label) == 0) return f.Path;
        return {};
    };
    const fs::path docs = pathOf("Документы");
    const fs::path downloads = pathOf("Загрузки");
    const fs::path desktop = pathOf("Рабочий стол");
    const fs::path projects = sage::DefaultProjectsDir();

    if (restore.empty()) unsetenv("HOME");
    else setenv("HOME", restore.c_str(), 1);
    fs::remove_all(home, ec);

    CHECK_TRUE(docs == home / "Документы");
    CHECK_TRUE(downloads == home / "Загрузки");
    CHECK_TRUE(desktop.empty());                 // объявлена, но не существует
    CHECK_TRUE(pathOf("Домой") == home);
    // Новые проекты — в «Документы», а не рядом с бинарником редактора.
    CHECK_TRUE(projects == home / "Документы" / "SAGE Projects");
}
#endif

// Версия подсистемы — её контракт, а не украшение: по нему игра понимает, что
// у неё под ногами. Проверяется, что запись каждой подсистемы осмысленна, а
// метка совпадает с номером — расхождение между ними видно только здесь.
TEST(Systems_registry_is_valid) {
    const auto& systems = sage::EngineSystems();
    CHECK_TRUE(systems.size() >= 15); // движок состоит из многих подсистем
    for (const sage::SystemVersion& s : systems) {
        CHECK_TRUE(s.Major >= 1);
        CHECK_EQ(s.Tag(), std::string("v") + std::to_string(s.Major));
        CHECK_TRUE(s.Name != nullptr && s.Name[0] != '\0');
        CHECK_TRUE(s.Summary != nullptr && s.Summary[0] != '\0');
    }
}

// Реестр — единственный список подсистем движка: он пишется в лог на старте и
// показывается в редакторе (Help > About). Пока подсистема в нём не названа,
// её для пользователя движка не существует — а GI, сеть, публичные переменные,
// база ассетов и пул потоков в списке отсутствовали, хотя у каждой свой
// каталог, свои тесты и свой раздел в README.
//
// Проверка именно списком имён, а не «размер >= N»: подсистему добавляют раз в
// полгода, и забыть про строку здесь легко именно потому, что без неё всё
// собирается и работает.
TEST(Systems_registry_names_every_subsystem_of_the_engine) {
    static const char* kExpected[] = {
        "Core", "Jobs", "RHI", "ECS / Scene", "Serialization", "Resources", "Assets",
        "Rendering", "Shadows", "Post-processing", "Lighting", "GI", "Materials",
        "Skybox", "Particles", "Animation", "Physics", "Audio", "Vars", "Scripting",
        "Network", "UI", "Fonts / Text", "Input", "Events", "Config",
    };
    const auto& systems = sage::EngineSystems();
    for (const char* expected : kExpected) {
        bool found = false;
        for (const sage::SystemVersion& s : systems)
            if (std::string(s.Name) == expected) found = true;
        if (!found) {
            ::sagetest::ReportFail(__FILE__, __LINE__,
                                   std::string("подсистемы нет в реестре: ") + expected);
        }
    }
}

// Ввод переписан целиком (устройства -> действия -> события, контексты,
// геймпад, ремаппинг), прежний InputMap удалён — это смена контракта, а не
// дополнение, и она обязана быть видна в списке подсистем. Рядом — события:
// подсистема, которой в списке не было вовсе.
TEST(Systems_registry_records_the_input_rewrite) {
    bool inputIsV2 = false;
    bool hasEvents = false;
    for (const sage::SystemVersion& s : sage::EngineSystems()) {
        if (std::string(s.Name) == "Input" && s.Major == 2) inputIsV2 = true;
        if (std::string(s.Name) == "Events") hasEvents = true;
    }
    CHECK_TRUE(inputIsV2);
    CHECK_TRUE(hasEvents);
}

TEST(Config_preset_low_disables_heavy_passes) {
    EngineConfig c;
    c.ApplyPreset(QualityPreset::Low);
    CHECK_FALSE(c.Shadows);
    CHECK_NEAR(c.RenderScale, 0.75f, 1e-5);
    CHECK_EQ(c.Msaa, 0);
}

TEST(Config_preset_ultra_enables_everything) {
    EngineConfig c;
    c.ApplyPreset(QualityPreset::Ultra);
    CHECK_TRUE(c.Shadows);
    CHECK_EQ(c.ShadowResolution, 4096);
    CHECK_EQ(c.Msaa, 4);
}

TEST(Config_preset_does_not_touch_window) {
    EngineConfig c;
    c.Width = 1920;
    c.Height = 1080;
    c.VSync = false;
    c.Mode = sage::WindowMode::Fullscreen;
    c.ApplyPreset(QualityPreset::Low);
    // Пресет качества не смеет трогать оконные параметры.
    CHECK_EQ(c.Width, 1920);
    CHECK_EQ(c.Height, 1080);
    CHECK_FALSE(c.VSync);
    CHECK_TRUE(c.Mode == sage::WindowMode::Fullscreen);
}

TEST(Config_presets_monotonic_shadow_resolution) {
    // Инвариант ряда пресетов: разрешение теней не убывает от Low к Ultra.
    EngineConfig lo, med, hi, ul;
    lo.ApplyPreset(QualityPreset::Low);
    med.ApplyPreset(QualityPreset::Medium);
    hi.ApplyPreset(QualityPreset::High);
    ul.ApplyPreset(QualityPreset::Ultra);
    CHECK_TRUE(lo.ShadowResolution <= med.ShadowResolution);
    CHECK_TRUE(med.ShadowResolution <= hi.ShadowResolution);
    CHECK_TRUE(hi.ShadowResolution <= ul.ShadowResolution);
}

TEST(Config_env_quality_preset_applied) {
#ifndef _WIN32
    setenv("SAGE_QUALITY", "LOW", 1); // регистронезависимо
    EngineConfig c;
    c.ApplyEnvOverrides();
    CHECK_FALSE(c.Shadows);

    // Точечная env-переменная действует ПОВЕРХ пресета.
    setenv("SAGE_SHADOWS", "1", 1);
    EngineConfig c2;
    c2.ApplyEnvOverrides();
    CHECK_TRUE(c2.Shadows);

    unsetenv("SAGE_QUALITY");
    unsetenv("SAGE_SHADOWS");
#endif
}

TEST(Config_preset_roundtrip_through_file) {
    EngineConfig c;
    c.ApplyPreset(QualityPreset::Medium);
    const char* path = "sage_test_preset.cfg";
    CHECK_TRUE(c.SaveFile(path));

    EngineConfig loaded;
    CHECK_TRUE(loaded.LoadFile(path));
    CHECK_TRUE(loaded.Shadows);
    CHECK_EQ(loaded.ShadowResolution, 1024);

    std::remove(path);
}

// Экранный GI — настройка графики: пресет решает, по силам ли он машине, файл
// её помнит, а выключенная она гасит звено у ЛЮБОЙ камеры, в том числе в
// базовом выводе камеры без своей обработки.
TEST(Config_screen_space_gi_is_a_graphics_switch) {
    EngineConfig low;
    low.ApplyPreset(QualityPreset::Low);
    CHECK_FALSE(low.ScreenSpaceGI);
    EngineConfig high;
    high.ApplyPreset(QualityPreset::High);
    CHECK_TRUE(high.ScreenSpaceGI);

    const char* path = "sage_test_gi.cfg";
    CHECK_TRUE(low.SaveFile(path));
    EngineConfig loaded;
    CHECK_TRUE(loaded.ScreenSpaceGI);   // умолчание — включён
    CHECK_TRUE(loaded.LoadFile(path));
    CHECK_FALSE(loaded.ScreenSpaceGI);
    std::remove(path);

    auto giEnabled = [](const sage::render::PostChain& chain) {
        for (const sage::render::PostEffect& e : chain.Effects)
            if (e.Kind == "ssgi" && e.Enabled) return true;
        return false;
    };
    Scene scene;
    EngineConfig& live = EngineConfig::Get();
    const bool was = live.ScreenSpaceGI;
    live.ScreenSpaceGI = true;
    CHECK_TRUE(giEnabled(sage::render::FramePostChain(scene, entt::null)));
    live.ScreenSpaceGI = false;
    CHECK_FALSE(giEnabled(sage::render::FramePostChain(scene, entt::null)));
    live.ScreenSpaceGI = was;
}

// --- Сохранения игры: прогресс игрока, а не сцена ------------------------------
//
// Сериализовалась только сцена — редакторный формат. Сохранять прогресс было
// нечем, и игре оставалось либо писать файлы в обход движка, либо не
// сохраняться вовсе.
#include "sage/assets/SaveGame.h"

#include <cstdlib>
#include <vector>
#include <filesystem>
#include <vector>

TEST(SaveGame_round_trips_progress_and_lists_slots) {
    // Уводим каталог сохранений во временный: тест не должен трогать реальный
    // прогресс того, кто его запускает.
    const std::string sandbox =
        (std::filesystem::temp_directory_path() / "sage_save_test").string();
    std::filesystem::remove_all(sandbox);
#ifdef _WIN32
    _putenv_s("APPDATA", sandbox.c_str());
#else
    setenv("XDG_DATA_HOME", sandbox.c_str(), 1);
#endif
    sage::save::SetGameName("TestGame");

    CHECK_FALSE(sage::save::Exists("slot1"));
    CHECK_TRUE(sage::save::Write("slot1", R"({"day":12,"hp":80})", 3));
    CHECK_TRUE(sage::save::Exists("slot1"));

    std::string payload;
    int version = 0;
    CHECK_TRUE(sage::save::Read("slot1", payload, &version));
    CHECK_EQ(version, 3);
    CHECK_TRUE(payload.find("\"day\"") != std::string::npos);

    // Слот виден в списке — по нему строится меню «Продолжить».
    std::vector<sage::save::SlotInfo> slots = sage::save::Slots();
    CHECK_EQ((int)slots.size(), 1);
    if (!slots.empty()) {
        CHECK_TRUE(slots[0].Name == "slot1");
        CHECK_EQ(slots[0].Version, 3);
        CHECK_TRUE(slots[0].SavedAtUnix > 0);
    }

    // Перезапись слота не плодит второй файл и обновляет содержимое.
    CHECK_TRUE(sage::save::Write("slot1", R"({"day":13})", 3));
    CHECK_EQ((int)sage::save::Slots().size(), 1);
    CHECK_TRUE(sage::save::Read("slot1", payload, nullptr));
    CHECK_TRUE(payload.find("13") != std::string::npos);

    CHECK_TRUE(sage::save::Delete("slot1"));
    CHECK_FALSE(sage::save::Exists("slot1"));
    std::filesystem::remove_all(sandbox);
}

// Имя слота приходит из игры и может прийти откуда угодно — из поля ввода, из
// имени персонажа, из сети. Путь наружу («../../.bashrc») означал бы запись за
// пределы папки сохранений, то есть порчу чужих файлов именем персонажа.
TEST(SaveGame_refuses_to_escape_its_directory) {
    const std::string sandbox =
        (std::filesystem::temp_directory_path() / "sage_save_escape").string();
    std::filesystem::remove_all(sandbox);
#ifdef _WIN32
    _putenv_s("APPDATA", sandbox.c_str());
#else
    setenv("XDG_DATA_HOME", sandbox.c_str(), 1);
#endif
    sage::save::SetGameName("TestGame");

    CHECK_TRUE(sage::save::Write("../../pwned", R"({"x":1})"));
    // Файл обязан лежать ВНУТРИ каталога сохранений, как бы его ни назвали.
    const std::filesystem::path dir = sage::save::Directory();
    int found = 0;
    for (const auto& e : std::filesystem::directory_iterator(dir)) {
        if (e.path().extension() == ".sagesave") ++found;
    }
    CHECK_EQ(found, 1);
    CHECK_FALSE(std::filesystem::exists(std::filesystem::path(sandbox) / "pwned.sagesave"));
    std::filesystem::remove_all(sandbox);
}

// --- Сглаживание: настройка обязана доезжать до буфера сцены ----------------
//
// `msaa` в конфиге читался, сохранялся и ставился пресетом Ultra в 4 — и не
// делал НИЧЕГО: сглаживание растеризатора работает на буфере, в котором
// геометрия растеризуется, а сцена рисуется в свой offscreen-буфер, который
// заводился всегда односэмпловым. Проверяем перевод настройки в число сэмплов
// и то, что FXAA при работающем MSAA выключается: два сглаживания подряд —
// это ровно та «мыльная картинка», от которой второе и не спасает.
TEST(Config_msaa_maps_to_scene_sample_count) {
    sage::EngineConfig cfg;
    cfg.Msaa = 0;  CHECK_EQ(sage::render::SceneSamples(cfg), 1);
    cfg.Msaa = 1;  CHECK_EQ(sage::render::SceneSamples(cfg), 1);
    cfg.Msaa = 2;  CHECK_EQ(sage::render::SceneSamples(cfg), 2);
    cfg.Msaa = 4;  CHECK_EQ(sage::render::SceneSamples(cfg), 4);
    cfg.Msaa = 8;  CHECK_EQ(sage::render::SceneSamples(cfg), 8);
    // Значение приходит от человека (файл, переменная окружения) — округляем
    // вниз до ступени растеризатора, а не притворяемся, что дали запрошенное.
    cfg.Msaa = 3;  CHECK_EQ(sage::render::SceneSamples(cfg), 2);
    cfg.Msaa = 64; CHECK_EQ(sage::render::SceneSamples(cfg), 8);
}

// FXAA И MSAA — РАЗНЫЕ СИСТЕМЫ, И ТЕПЕРЬ ЭТО ВИДНО ПО ТИПУ.
//
// Раньше FXAA был полем настроек проекта рядом с MSAA, и их приходилось
// разводить правилом «если MSAA включён, FXAA в тракт не класть». Теперь FXAA —
// звено пост-обработки КАМЕРЫ, а MSAA — настройка буфера сцены: они лежат в
// разных местах, и путать их негде. Умолчание камеры FXAA не содержит: кромки
// лечит MSAA, включённый по умолчанию.
TEST(Post_default_camera_chain_has_no_fxaa) {
    const sage::render::PostChain chain = sage::render::PostChain::Default();
    for (const sage::render::PostEffect& e : chain.Effects) CHECK_TRUE(e.Kind != "fxaa");
}

// Пресет Ultra обещает MSAA — и обещание должно доходить до буфера сцены.
TEST(Config_ultra_preset_really_enables_msaa) {
    sage::EngineConfig cfg;
    cfg.ApplyPreset(sage::QualityPreset::Ultra);
    CHECK_TRUE(sage::render::SceneSamples(cfg) > 1);
    CHECK_TRUE(cfg.ShadowResolution >= 2048);
}

// --- Производные в общем блоке освещения запрещены -------------------------
//
// kPbrSharedGlsl встраивается в ШЕСТЬ разных шейдеров, и ни один из них не
// контролирует, из какого места вызовется освещение. Внутри него уже стоит
// ветвление по каскадам, а сам вызов приходит из тернарника по uniform-условию,
// который компилятор вправе собрать настоящей веткой, — и производные там
// спецификация объявляет неопределёнными.
//
// Это не теория. Ровно так и случилось: length(fwidth(worldPos)) в расчёте тени
// работал на программном растеризаторе (и в эталонных кадрах CI), а на
// настоящей видеокарте вернул мусор — NaN уехал в тень, оттуда в яркость, ACES
// зажал NaN в ноль, и ВСЯ освещённая геометрия стала чёрной. Небо и сетка
// рисовались как ни в чём не бывало: они идут мимо PBR. Ни один тест этого не
// заметил, потому что проверять картинку было не на чем.
//
// Проверка текстовая и потому ловит это ДО сборки шейдера, на любой машине.
TEST(PbrShader_has_no_screen_space_derivatives) {
    const std::string glsl = sage::render::kPbrSharedGlsl;
    for (const char* fn : {"dFdx", "dFdy", "fwidth"}) {
        const size_t at = glsl.find(fn);
        if (at != std::string::npos) {
            // Упоминание в комментарии — законно (там объясняется, почему их
            // тут нет). Ищем только вызовы: имя, за которым идёт скобка.
            size_t p = at;
            bool call = false;
            while (p != std::string::npos) {
                const size_t after = p + std::strlen(fn);
                if (after < glsl.size() && glsl[after] == '(') {
                    // Строка, в которой нашли, — комментарий?
                    const size_t lineStart = glsl.rfind('\n', p);
                    const std::string line =
                        glsl.substr(lineStart == std::string::npos ? 0 : lineStart + 1,
                                    p - (lineStart == std::string::npos ? 0 : lineStart + 1));
                    if (line.find("//") == std::string::npos) { call = true; break; }
                }
                p = glsl.find(fn, p + 1);
            }
            CHECK_FALSE(call);
        }
    }
}

// Запись сохранения не оставляет за собой временный файл и переживает
// перезапись «на живую».
//
// Временный файл — механизм атомарной замены (пишем рядом, потом
// переименовываем), и если он остаётся на диске, значит замена не состоялась:
// прогресс записан «куда-то», а слот остался прежним. Заметить это по игре
// нельзя — она сообщает об успехе, — поэтому проверяем каталог.
TEST(SaveGame_leaves_no_temporary_file_behind) {
    const std::string sandbox =
        (std::filesystem::temp_directory_path() / "sage_save_tmpcheck").string();
    std::filesystem::remove_all(sandbox);
#ifdef _WIN32
    _putenv_s("APPDATA", sandbox.c_str());
#else
    setenv("XDG_DATA_HOME", sandbox.c_str(), 1);
#endif
    sage::save::SetGameName("TestGame");

    for (int i = 0; i < 3; ++i) {
        CHECK_TRUE(sage::save::Write("slot", R"({"n":1})", 1));
    }

    int saves = 0, temps = 0;
    for (const auto& e : std::filesystem::directory_iterator(sage::save::Directory())) {
        if (e.path().extension() == ".sagesave") ++saves;
        if (e.path().extension() == ".tmp") ++temps;
    }
    CHECK_EQ(saves, 1);
    CHECK_EQ(temps, 0);

    // И содержимое читается целиком, а не обрывается на середине.
    std::string payload;
    CHECK_TRUE(sage::save::Read("slot", payload, nullptr));
    CHECK_TRUE(payload.find("\"n\"") != std::string::npos);
    std::filesystem::remove_all(sandbox);
}

// Дальность теней и флаги «не отбрасывать тень / не отражаться» переживают
// запись сцены. Оба поля появились ради вида от первого лица и масштаба мира —
// и оба бесполезны, если теряются при сохранении.
TEST(Scene_keeps_shadow_distance_and_renderer_flags) {
    Scene scene("S");
    scene.Lighting.Shadows.Distance = 45.0f;
    GameObject hand = scene.CreateObject("Hand");
    MeshRendererComponent& mr = hand.Renderer();
    // Меш НЕ назначаем: тест про поля, а куб при загрузке потянул бы за собой
    // ресурсы, то есть графический девайс, которого в модульных тестах нет.
    mr.Ref = MeshRef{MeshRef::Type::None, ""};
    mr.CastShadows = false;
    mr.InReflections = false;

    const std::string text = SceneSerializer::SaveToString(scene);
    std::unique_ptr<Scene> back = SceneSerializer::LoadFromString(text);
    CHECK_NEAR(back->Lighting.Shadows.Distance, 45.0f, 1e-4f);

    bool found = false;
    for (auto e : back->Registry().view<MeshRendererComponent>()) {
        const MeshRendererComponent& r = back->Registry().get<MeshRendererComponent>(e);
        found = true;
        CHECK_FALSE(r.CastShadows);
        CHECK_FALSE(r.InReflections);
    }
    CHECK_TRUE(found);
}

// --- Захват курсора: старый ключ способа захвата -----------------------------
//
// Способ захвата прежних версий («cursorLock»: auto/system/software) убран —
// захват один, системный. Файл настроек со старым ключом обязан читаться, а
// новый файл этот ключ больше не пишет.
TEST(Config_old_cursor_lock_key_is_ignored_and_not_written) {
    const std::filesystem::path p = std::filesystem::temp_directory_path() / "sage_cursorlock_test.cfg";
    {
        std::ofstream f(p);
        f << R"({"window": {"width": 1024, "cursorLock": "software"}})";
    }
    sage::EngineConfig c;
    CHECK_TRUE(c.LoadFile(p.string()));
    CHECK_EQ(c.Width, 1024);
    CHECK_TRUE(c.SaveFile(p.string()));
    std::ifstream in(p);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    CHECK_TRUE(text.find("cursorLock") == std::string::npos);
    std::filesystem::remove(p);
}

// --- Лимит кадров: заданный, фоновый, простой слоёв ---------------------------
#include "sage/app/Application.h"

TEST(FrameCap_takes_the_strictest_of_user_background_and_idle) {
    CHECK_EQ(sage::EffectiveFrameCap(0, 30, true, 0), 0);      // в фокусе, всем нужны кадры — без лимита
    CHECK_EQ(sage::EffectiveFrameCap(0, 30, false, 0), 30);    // окно в фоне
    CHECK_EQ(sage::EffectiveFrameCap(144, 30, false, 0), 30);
    CHECK_EQ(sage::EffectiveFrameCap(20, 30, false, 0), 20);   // свой лимит строже фонового
    CHECK_EQ(sage::EffectiveFrameCap(0, 0, false, 0), 0);      // фоновый выключен
    CHECK_EQ(sage::EffectiveFrameCap(0, 30, true, 30), 30);    // простаивающий редактор
    CHECK_EQ(sage::EffectiveFrameCap(60, 30, true, 30), 30);
    sage::EngineConfig cfg;
    CHECK_EQ(cfg.BackgroundFrameCap, 30);
    CHECK_EQ(sage::AppConfig::FromEngineConfig(cfg).BackgroundFrameCap, 30);
}

// Профиль качества — полный набор значений, а не «поверх прежнего»: раньше
// «Низкое» после «Ультра» оставляло часть ультра-значений, и один и тот же
// профиль давал разную картинку в зависимости от того, что стояло до него.
TEST(Config_preset_does_not_depend_on_previous_state) {
    for (int i = 0; i < sage::kQualityPresetCount; ++i) {
        const auto p = (QualityPreset)i;
        EngineConfig fresh;
        fresh.ApplyPreset(p);
        for (int k = 0; k < sage::kQualityPresetCount; ++k) {
            EngineConfig c;
            c.ApplyPreset((QualityPreset)k);
            c.ApplyPreset(p);
            CHECK_TRUE(c.MatchesPreset(p));
            CHECK_EQ(c.ToJsonString(), fresh.ToJsonString());
        }
    }
}

// Индикатор «свои настройки» и «Вернуть к профилю» опираются на это.
TEST(Config_tweaked_profile_is_custom_until_reapplied) {
    EngineConfig c;
    c.ApplyPreset(QualityPreset::Medium);
    QualityPreset cur = QualityPreset::Ultra;
    CHECK_TRUE(c.CurrentPreset(cur));
    CHECK_TRUE(cur == QualityPreset::Medium);
    c.ShadowResolution = 4096;
    CHECK_FALSE(c.CurrentPreset(cur));
    CHECK_EQ(c.QualityProfile, std::string("medium")); // выбранный профиль помнится
    QualityPreset chosen = QualityPreset::Low;
    CHECK_TRUE(sage::QualityPresetFromKey(c.QualityProfile, chosen));
    c.ApplyPreset(chosen);
    CHECK_TRUE(c.CurrentPreset(cur));
    CHECK_TRUE(cur == QualityPreset::Medium);
}

TEST(Config_presets_are_distinct_and_keys_round_trip) {
    for (int i = 0; i < sage::kQualityPresetCount; ++i) {
        QualityPreset back;
        CHECK_TRUE(sage::QualityPresetFromKey(sage::QualityPresetKey((QualityPreset)i), back));
        CHECK_EQ((int)back, i);
        EngineConfig a;
        a.ApplyPreset((QualityPreset)i);
        for (int k = 0; k < sage::kQualityPresetCount; ++k)
            if (k != i) CHECK_FALSE(a.MatchesPreset((QualityPreset)k));
    }
    QualityPreset dummy;
    CHECK_FALSE(sage::QualityPresetFromKey("bogus", dummy));
}

// Файл, правленный руками (или старой версией), не должен ставить движку
// невозможные значения: отрицательное окно, MSAA ×3, карту теней 3000.
TEST(Config_load_sanitizes_impossible_values) {
    const char* path = "sage_test_sanitize.cfg";
    {
        std::ofstream f(path);
        f << R"({"window":{"width":-5,"height":100000,"monitor":-7,"refreshRate":-60,"msaa":3,"frameCap":-1},
                 "display":{"renderScale":9.0},
                 "graphics":{"profile":"bogus","shadowResolution":3000,"shadowCascades":9,"shadowDistance":-1}})";
    }
    EngineConfig c;
    CHECK_TRUE(c.LoadFile(path));
    CHECK_TRUE(c.Width >= 320);
    CHECK_TRUE(c.Height <= 16384);
    CHECK_EQ(c.Monitor, -1);
    CHECK_EQ(c.RefreshRate, 0);
    CHECK_EQ(c.Msaa, 2);
    CHECK_EQ(c.FrameCap, 0);
    CHECK_TRUE(c.RenderScale <= 2.0f);
    CHECK_EQ(c.ShadowResolution, 2048);
    CHECK_TRUE(c.ShadowCascades <= 3);
    CHECK_TRUE(c.ShadowDistance >= 10.0f);
    CHECK_EQ(c.QualityProfile, std::string("high"));
    std::remove(path);
}

// Монитор, частота и выбранный профиль раньше не сохранялись вовсе: игра
// всегда открывалась на основном мониторе с частотой «как получится».
TEST(Config_monitor_refresh_and_profile_round_trip) {
    const char* path = "sage_test_display.cfg";
    EngineConfig c;
    c.ApplyPreset(QualityPreset::Minimal);
    c.Monitor = 1;
    c.RefreshRate = 144;
    c.Mode = sage::WindowMode::Fullscreen;
    c.Width = 2560;
    c.Height = 1440;
    CHECK_TRUE(c.SaveFile(path));
    EngineConfig l;
    CHECK_TRUE(l.LoadFile(path));
    CHECK_EQ(l.Monitor, 1);
    CHECK_EQ(l.RefreshRate, 144);
    CHECK_TRUE(l.Mode == sage::WindowMode::Fullscreen);
    CHECK_EQ(l.Width, 2560);
    CHECK_EQ(l.Height, 1440);
    CHECK_EQ(l.QualityProfile, std::string("minimal"));
    CHECK_TRUE(l.MatchesPreset(QualityPreset::Minimal));
    std::remove(path);
}

TEST(Config_gpu_instancing_defaults_on_and_round_trips_both_modes) {
    const std::string path = "sage_gpu_instancing_test.cfg";
    CHECK_TRUE(EngineConfig{}.GpuInstancing);
    for (bool enabled : {false, true}) {
        EngineConfig authored;
        authored.GpuInstancing = enabled;
        CHECK_TRUE(authored.SaveFile(path));
        CHECK_TRUE(authored.ToJsonString().find("gpuInstancing") != std::string::npos);
        EngineConfig loaded;
        loaded.GpuInstancing = !enabled;
        CHECK_TRUE(loaded.LoadFile(path));
        CHECK_EQ(loaded.GpuInstancing, enabled);
    }
    { std::ofstream out(path); out << R"({"graphics":{}})"; }
    EngineConfig legacy;
    CHECK_TRUE(legacy.LoadFile(path));
    CHECK_TRUE(legacy.GpuInstancing);
    { std::ofstream out(path); out << R"({"graphics":{"gpuInstancing":"off"}})"; }
    CHECK_FALSE(legacy.LoadFile(path));
    CHECK_TRUE(legacy.GpuInstancing);
    std::remove(path.c_str());
}
