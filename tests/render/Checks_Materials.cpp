// ---------------------------------------------------------------------------
// МАТЕРИАЛ ДОХОДИТ ДО ПИКСЕЛЕЙ.
//
// Материалы были покрыты проверками только «изнутри»: что .sagemat читается,
// что кэш отдаёт тот же указатель, что поля переживают запись. Всё это может
// быть верно, а объект на экране — не меняться, и ровно это и произошло: путь
// от правки в редакторе до цвета на объекте не проверял никто.
//
// Здесь проверяется он целиком и по КАРТИНКЕ: назначили материал — объект
// перекрасился; подвинули ползунок — кадр изменился; сохранили и перечитали —
// выглядит так же. Числа берутся из области экрана, где стоит сам объект, а не
// из среднего по кадру: небо и пол дали бы одинаковый ответ на что угодно.
// ---------------------------------------------------------------------------
#include "Fixture.h"

#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <glm/gtc/matrix_transform.hpp>

#include "sage/ecs/RenderComponents.h"
#include "sage/render/Material.h"
#include "sage/render/ResourceManager.h"
#include "sage/render/Texture.h"
#include "sage/core/Config.h"
#include "sage/core/Stats.h"
#include "sage/scene/Components.h"
#include "sage/scene/Scene.h"

namespace fs = std::filesystem;

namespace sage::rendertest {
namespace {

// Средний цвет прямоугольника кадра в долях 0..1. Прямоугольник задаётся
// долями ширины и высоты, чтобы проверки не зависели от размера кадра.
glm::vec3 PatchColor(const Image& img, float x0, float y0, float x1, float y1) {
    if (img.Empty()) return glm::vec3(0.0f);
    const int ix0 = (int)(x0 * img.Width), ix1 = (int)(x1 * img.Width);
    const int iy0 = (int)(y0 * img.Height), iy1 = (int)(y1 * img.Height);
    double r = 0, g = 0, b = 0;
    long n = 0;
    for (int y = iy0; y < iy1; ++y) {
        for (int x = ix0; x < ix1; ++x) {
            const size_t i = ((size_t)y * img.Width + x) * 3;
            if (i + 2 >= img.Pixels.size()) continue;
            r += img.Pixels[i]; g += img.Pixels[i + 1]; b += img.Pixels[i + 2];
            ++n;
        }
    }
    if (n == 0) return glm::vec3(0.0f);
    return glm::vec3((float)(r / n / 255.0), (float)(g / n / 255.0), (float)(b / n / 255.0));
}

// Сцена под проверку материала: один шар в центре кадра на тёмном полу.
// Шар, а не куб: на изогнутой поверхности видно и блик, и шероховатость, то
// есть ровно то, ради чего материал и настраивают.
std::unique_ptr<Scene> MakeMaterialScene(GameObject& outBall) {
    auto scene = std::make_unique<Scene>("MaterialTest");
    scene->Lighting.Sun.Direction = glm::normalize(glm::vec3(-0.3f, -0.7f, -0.6f));
    // Экспозиция этой сцены — прежняя: проверки ниже мерят РАЗНИЦЫ (блик
    // гладкого и матового, AO, свечение), и белый шар в насыщении их съел бы.
    // Интенсивность 1 теперь значит «белое под солнцем белое» (π, см.
    // PbrContrib), поэтому прежние 1.6 записаны как 1.6/π.
    scene->Lighting.Sun.Intensity = 1.6f / 3.14159265f;
    scene->Lighting.Sun.Color = {1.0f, 1.0f, 1.0f};
    scene->Lighting.SkyColor = {0.10f, 0.11f, 0.13f};
    scene->Lighting.GroundColor = {0.05f, 0.05f, 0.05f};
    scene->Lighting.AmbientStrength = 0.25f;
    // Ambient здесь задан ЯВНО и небу не подчиняется — значит «свои значения»
    // (см. LightingEnvironment::AmbientMode). Выключенное небо иначе забирает
    // с собой и окружающий свет, и проверять было бы нечего: чёрный кадр.
    scene->Lighting.AmbientMode = LightingEnvironment::AmbientSource::Custom;
    scene->Lighting.Skybox.Enabled = false;

    GameObject ground = scene->CreateObject("Ground");
    ground.GetTransform().Scale = {14.0f, 1.0f, 14.0f};
    ground.Renderer().Ref = MeshRef{MeshRef::Type::Plane};
    ground.Renderer().MeshPtr = ResourceManager::Instance().GetPrimitive(MeshRef::Type::Plane);
    ground.Renderer().Color = {0.06f, 0.06f, 0.07f};

    outBall = scene->CreateObject("Ball");
    outBall.GetTransform().Position = {0.0f, 1.0f, 0.0f};
    outBall.GetTransform().Scale = {2.0f, 2.0f, 2.0f};
    outBall.Renderer().Ref = MeshRef{MeshRef::Type::Sphere};
    outBall.Renderer().MeshPtr = ResourceManager::Instance().GetPrimitive(MeshRef::Type::Sphere);
    return scene;
}

// Пятно в середине кадра — там, где стоит шар.
glm::vec3 BallColor(const Image& img) { return PatchColor(img, 0.42f, 0.36f, 0.58f, 0.56f); }

// Самый яркий пиксель области — то есть БЛИК.
//
// Шероховатость видна именно в нём: она не красит поверхность, а размазывает
// отражение источника. В среднем по шару её почти не видно (энергия та же,
// просто распределена шире), и мерить её средним — значит написать проверку,
// которая пройдёт и при полностью потерянном параметре.
float BallHighlight(const Image& img) {
    if (img.Empty()) return 0.0f;
    const int ix0 = (int)(0.34f * img.Width), ix1 = (int)(0.66f * img.Width);
    const int iy0 = (int)(0.28f * img.Height), iy1 = (int)(0.64f * img.Height);
    int best = 0;
    for (int y = iy0; y < iy1; ++y) {
        for (int x = ix0; x < ix1; ++x) {
            const size_t i = ((size_t)y * img.Width + x) * 3;
            if (i + 2 >= img.Pixels.size()) continue;
            const int luma = (img.Pixels[i] * 30 + img.Pixels[i + 1] * 59 + img.Pixels[i + 2] * 11) / 100;
            if (luma > best) best = luma;
        }
    }
    return (float)best / 255.0f;
}

Image Shot(FrameRenderer& r, Scene& scene) {
    return RenderFrame(r, scene, PerspectiveProj(), BaseChain(), kW, kH);
}

// --- 1. Материал красит объект, и правка видна СРАЗУ -----------------------
//
// «Сразу» — это без пересоздания сущности и без перезагрузки сцены: редактор
// правит поля в общем экземпляре Material, и следующий же кадр обязан выйти
// другим. Проверяется именно так, как это делает редактор.
void TestMaterialPaintsAndUpdatesLive(FrameRenderer& r) {
    GameObject ball;
    std::unique_ptr<Scene> scene = MakeMaterialScene(ball);

    auto material = std::make_shared<Material>();
    material->Albedo = {0.85f, 0.15f, 0.15f};   // красный
    material->Metallic = 0.0f;
    material->Roughness = 0.6f;
    ball.Renderer().MaterialPtr = material;

    const glm::vec3 red = BallColor(Shot(r, *scene));

    // Ползунок цвета в редакторе — это ровно такая же запись в поле.
    material->Albedo = {0.15f, 0.15f, 0.85f};   // синий
    const glm::vec3 blue = BallColor(Shot(r, *scene));

    std::printf("       материал: красный (%.2f, %.2f, %.2f) -> синий (%.2f, %.2f, %.2f)\n",
                red.r, red.g, red.b, blue.r, blue.g, blue.b);

    Check(red.r > red.b + 0.10f, "материал красит объект в свой цвет");
    Check(blue.b > blue.r + 0.10f, "правка материала видна в следующем же кадре");
}

// --- 2. Один файл — один материал, как бы путь ни написали -----------------
//
// ГЛАВНАЯ проверка этого набора. В редакторе сущность держит ссылку
// ОТНОСИТЕЛЬНО ПРОЕКТА ("assets/x.sagemat"), а панель ассетов — настоящий путь
// в файловой системе. Пока ключом кэша был путь «как дали», на один файл
// заводилось два объекта Material: редактор правил свой, рендер рисовал свой.
// Со стороны это и выглядело как «редактор материалов не работает».
//
// Здесь тот же путь пройден до пикселей: назначаем ОТНОСИТЕЛЬНЫМ, правим
// АБСОЛЮТНЫМ, смотрим на объект.
void TestEditingByAnotherSpellingReachesTheObject(FrameRenderer& r) {
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "sage_matpath";
    fs::create_directories(dir / "assets", ec);
    const fs::path saved = fs::current_path(ec);
    fs::current_path(dir, ec);

    {
        std::ofstream f("assets/ball.sagemat");
        f << R"({"albedo":[0.85,0.15,0.15],"metallic":0.0,"roughness":0.6})";
    }

    GameObject ball;
    std::unique_ptr<Scene> scene = MakeMaterialScene(ball);

    // Так материал приезжает из сцены: ссылкой относительно проекта.
    ball.Renderer().MaterialPath = "assets/ball.sagemat";
    ball.Renderer().MaterialPtr = ResourceManager::Instance().GetMaterial("assets/ball.sagemat");
    const glm::vec3 before = BallColor(Shot(r, *scene));

    // А так его открывает панель ассетов — полным путём.
    const std::string full = (fs::current_path(ec) / "assets" / "ball.sagemat").string();
    std::shared_ptr<Material> edited = ResourceManager::Instance().GetMaterial(full);
    Check(edited == ball.Renderer().MaterialPtr, "один файл материала — один объект в кэше");
    if (edited) edited->Albedo = {0.15f, 0.15f, 0.85f};

    const glm::vec3 after = BallColor(Shot(r, *scene));
    std::printf("       правка другим написанием пути: (%.2f, %.2f, %.2f) -> (%.2f, %.2f, %.2f)\n",
                before.r, before.g, before.b, after.r, after.g, after.b);
    Check(before.r > before.b + 0.10f && after.b > after.r + 0.10f,
          "правка материала из панели ассетов доходит до объекта сцены");

    ResourceManager::Instance().Clear();
    fs::current_path(saved, ec);
    fs::remove_all(dir, ec);
}

// --- 3. Metallic и Roughness доходят до шейдера ----------------------------
//
// Это не «ещё два поля»: металл и диэлектрик считаются в шейдере разными
// формулами, и если фактор не доехал, материал выглядит правдоподобно —
// просто всегда одинаково. Проверяем по разнице кадров.
void TestPbrFactorsReachTheShader(FrameRenderer& r) {
    GameObject ball;
    std::unique_ptr<Scene> scene = MakeMaterialScene(ball);
    auto material = std::make_shared<Material>();
    material->Albedo = {0.9f, 0.9f, 0.9f};
    ball.Renderer().MaterialPtr = material;

    material->Metallic = 0.0f;
    material->Roughness = 0.15f;
    const glm::vec3 dielectric = BallColor(Shot(r, *scene));

    material->Metallic = 1.0f;
    const glm::vec3 metal = BallColor(Shot(r, *scene));

    const float metalDiff = std::abs(metal.r - dielectric.r);
    // Шероховатость меряется по БЛИКУ, а не по среднему цвету: она размазывает
    // отражение источника, почти не меняя суммарную яркость шара.
    material->Metallic = 0.0f;
    material->Roughness = 0.05f;
    const float sharp = BallHighlight(Shot(r, *scene));
    material->Roughness = 1.0f;
    const float matte = BallHighlight(Shot(r, *scene));

    std::printf("       диэлектрик %.3f, металл %.3f (разница %.3f); блик: гладкий %.3f, матовый %.3f\n",
                dielectric.r, metal.r, metalDiff, sharp, matte);
    // Металл теряет рассеянную составляющую и заметно темнеет.
    Check(metalDiff > 0.05f, "Metallic доходит до шейдера");
    Check(sharp > matte + 0.02f, "Roughness доходит до шейдера: гладкий бликует ярче матового");
}

// --- 4. Прозрачность действительно смешивает -------------------------------
//
// Полупрозрачный материал уходит в отдельный проход. Ошибка здесь выглядит
// одним из двух: объект рисуется как непрозрачный (прозрачность потерялась) или
// пропадает совсем (не попал ни в один проход). Оба случая ловятся сравнением
// с фоном за объектом.
void TestOpacityBlends(FrameRenderer& r) {
    GameObject ball;
    std::unique_ptr<Scene> scene = MakeMaterialScene(ball);
    auto material = std::make_shared<Material>();
    material->Albedo = {0.9f, 0.9f, 0.9f};
    ball.Renderer().MaterialPtr = material;

    const glm::vec3 opaque = BallColor(Shot(r, *scene));

    // Тот же кадр без шара — фон, сквозь который будем смотреть.
    ball.Renderer().MeshPtr = nullptr;
    const glm::vec3 empty = BallColor(Shot(r, *scene));
    ball.Renderer().MeshPtr = ResourceManager::Instance().GetPrimitive(MeshRef::Type::Sphere);

    material->Opacity = 0.35f;
    const glm::vec3 glass = BallColor(Shot(r, *scene));

    std::printf("       непрозрачный %.3f, стекло %.3f, пусто %.3f\n", opaque.r, glass.r, empty.r);
    // Стекло обязано быть МЕЖДУ пустым кадром и непрозрачным шаром: ближе к
    // непрозрачному — прозрачность потерялась, совпало с пустым — объект
    // не нарисовался вовсе.
    Check(std::abs(glass.r - opaque.r) > 0.05f, "прозрачность не игнорируется");
    Check(std::abs(glass.r - empty.r) > 0.03f, "полупрозрачный объект всё-таки рисуется");
}

// --- 5. Круг «сохранить -> перечитать» не меняет вид -----------------------
//
// Редактор пишет .sagemat и потом читает его обратно. Если запись и чтение
// разойдутся хоть в одном поле, объект после перезапуска проекта будет
// выглядеть иначе, чем его настроили, — и виноватым окажется «рендер».
void TestSaveReloadKeepsTheLook(FrameRenderer& r) {
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "sage_matroundtrip";
    fs::create_directories(dir, ec);
    const fs::path file = dir / "gold.sagemat";

    GameObject ball;
    std::unique_ptr<Scene> scene = MakeMaterialScene(ball);

    Material authored;
    authored.Albedo = {0.90f, 0.70f, 0.25f};
    authored.Metallic = 0.85f;
    authored.Roughness = 0.25f;
    authored.Emissive = {0.10f, 0.05f, 0.0f};
    authored.EmissiveStrength = 1.5f;
    authored.Opacity = 1.0f;
    authored.Render.UVScaleX = 3.0f;

    auto inMemory = std::make_shared<Material>(authored);
    ball.Renderer().MaterialPtr = inMemory;
    const glm::vec3 before = BallColor(Shot(r, *scene));

    authored.SaveToFile(file.string());
    auto loaded = std::make_shared<Material>(Material::LoadFromFile(file.string()));
    ball.Renderer().MaterialPtr = loaded;
    const glm::vec3 after = BallColor(Shot(r, *scene));

    const float diff = std::abs(before.r - after.r) + std::abs(before.g - after.g) +
                       std::abs(before.b - after.b);
    std::printf("       до записи (%.3f, %.3f, %.3f), после чтения (%.3f, %.3f, %.3f), расхождение %.4f\n",
                before.r, before.g, before.b, after.r, after.g, after.b, diff);
    Check(diff < 0.01f, "материал переживает запись и чтение без изменения вида");
    Check(std::abs(loaded->Render.UVScaleX - 3.0f) < 1e-4f, "свойства рендера переживают файл");

    fs::remove_all(dir, ec);
}

// --- 6. Свечение светится ---------------------------------------------------
void TestEmissiveShows(FrameRenderer& r) {
    GameObject ball;
    std::unique_ptr<Scene> scene = MakeMaterialScene(ball);
    auto material = std::make_shared<Material>();
    material->Albedo = {0.2f, 0.2f, 0.2f};
    ball.Renderer().MaterialPtr = material;

    const glm::vec3 dark = BallColor(Shot(r, *scene));
    material->Emissive = {0.0f, 0.8f, 0.0f};
    material->EmissiveStrength = 2.0f;
    const glm::vec3 glowing = BallColor(Shot(r, *scene));

    std::printf("       без свечения зелёный %.3f, со свечением %.3f\n", dark.g, glowing.g);
    Check(glowing.g > dark.g + 0.15f, "свечение материала видно на объекте");
}

// --- 6б. Без освещения: цвет как есть ---------------------------------------
//
// Мультяшные модели (KHR_materials_unlit) задуманы плоской заливкой. В полной
// темноте освещённый шар чёрный, а шар «без освещения» — своего цвета: иначе
// режим ничего не делает, и тун-модель покрыта светом и тенями.
void TestUnlitIgnoresLight(FrameRenderer& r) {
    GameObject ball;
    std::unique_ptr<Scene> scene = MakeMaterialScene(ball);
    scene->Lighting.Sun.Intensity = 0.0f;
    scene->Lighting.AmbientStrength = 0.0f;
    auto material = std::make_shared<Material>();
    material->Albedo = {0.9f, 0.3f, 0.1f};
    ball.Renderer().MaterialPtr = material;

    const glm::vec3 lit = BallColor(Shot(r, *scene));
    material->Render.Unlit = true;
    const glm::vec3 flat = BallColor(Shot(r, *scene));

    std::printf("       в темноте: освещённый %.3f, без освещения %.3f\n", lit.r, flat.r);
    Check(lit.r < 0.08f, "освещённый шар в полной темноте чёрный");
    Check(flat.r > 0.5f && flat.r > flat.b + 0.3f, "материал без освещения — своего цвета и в темноте");
}

// --- 7. Карта альбедо и её ПОВТОР ------------------------------------------
//
// Текстурный путь отрисовки — отдельный от плоского цвета (см. RenderBatch:
// материал с картами уходит в него), и сломать его можно, не задев цветной.
// А повтор (UVScale) — то, без чего текстурированный пол невозможен: развёртка
// примитивов движка 0..1 на грань, и одна плитка растягивается на сто метров.
//
// Проверяется по КРОМКАМ, а не по среднему цвету: повтор не меняет среднюю
// яркость шахматки, он меняет число переходов. Средним такую проверку не
// написать — она прошла бы и при полностью потерянном множителе.
void TestAlbedoMapAndTiling(FrameRenderer& r) {
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "sage_mattex";
    fs::create_directories(dir, ec);
    const fs::path file = dir / "checker.png";

    // Шахматка 64x64 клетками по 8 пикселей: она сама себе эталон — по числу
    // кромок видно, сколько раз её уложили.
    Image checker;
    checker.Width = 64;
    checker.Height = 64;
    checker.Pixels.assign((size_t)checker.Width * checker.Height * 3, 0);
    for (int y = 0; y < checker.Height; ++y) {
        for (int x = 0; x < checker.Width; ++x) {
            const bool light = ((x / 8) + (y / 8)) % 2 == 0;
            const size_t i = ((size_t)y * checker.Width + x) * 3;
            checker.Pixels[i] = checker.Pixels[i + 1] = checker.Pixels[i + 2] = light ? 235 : 60;
        }
    }
    if (!SavePng(file.string(), checker)) {
        std::printf("       не удалось записать шахматку — проверка пропущена\n");
        CountFail();
        return;
    }

    GameObject ball;
    std::unique_ptr<Scene> scene = MakeMaterialScene(ball);
    // Плоскость, а не шар: повтор смотрят на полу, и на плоскости кромки
    // считаются без искажений сферической развёртки.
    ball.GetTransform().Position = {0.0f, 0.02f, 0.0f};
    ball.GetTransform().Scale = {6.0f, 1.0f, 6.0f};
    ball.Renderer().Ref = MeshRef{MeshRef::Type::Plane};
    ball.Renderer().MeshPtr = ResourceManager::Instance().GetPrimitive(MeshRef::Type::Plane);

    auto material = std::make_shared<Material>();
    material->Albedo = {1.0f, 1.0f, 1.0f};
    material->Roughness = 0.9f;
    material->TexturePath = file.string();
    ResourceManager::Instance().ResolveMaterialTextures(*material);
    if (!material->AlbedoTex) {
        std::printf("       карта альбедо не загрузилась\n");
        CountFail();
        fs::remove_all(dir, ec);
        return;
    }
    ball.Renderer().MaterialPtr = material;

    // Число кромок в кадре: сумма модулей разностей соседних пикселей.
    auto edges = [](const Image& img) {
        long long sum = 0;
        for (int y = 0; y < img.Height; ++y) {
            for (int x = 1; x < img.Width; ++x) {
                const size_t i = ((size_t)y * img.Width + x) * 3;
                sum += std::abs((int)img.Pixels[i] - (int)img.Pixels[i - 3]);
            }
        }
        return (double)sum / (double)(img.Width * img.Height);
    };

    material->Render.UVScaleX = material->Render.UVScaleY = 1.0f;
    const Image once = Shot(r, *scene);
    const double e1 = edges(once);

    material->Render.UVScaleX = material->Render.UVScaleY = 6.0f;
    const Image many = Shot(r, *scene);
    const double e6 = edges(many);

    std::printf("       кромок: один повтор %.2f, шесть повторов %.2f\n", e1, e6);
    Check(e1 > 1.0, "карта альбедо видна на объекте");
    Check(e6 > e1 * 1.5, "повтор текстуры (UVScale) доходит до шейдера");

    // --- ОБЩИЙ РЕЖИМ: одно число на обе оси ---------------------------------
    // Второе поле при этом не участвует вовсе — именно за этим режим и нужен:
    // у песка и штукатурки направления нет, и следить за двумя числами,
    // которые обязаны совпадать, не за чем.
    material->Render.Tiling = MaterialRender::TilingMode::Uniform;
    material->Render.UVScaleX = 6.0f;
    material->Render.UVScaleY = 1.0f;   // намеренно другое
    const double eUniform = edges(Shot(r, *scene));
    std::printf("       кромок: общий режим %.2f (раздельный 6/6 — %.2f)\n", eUniform, e6);
    Check(std::fabs(eUniform - e6) < e6 * 0.25,
          "общий режим укладывает по обеим осям, а не по одной");

    // --- ПО РАЗМЕРУ ОБЪЕКТА: повторов НА МЕТР -------------------------------
    // Плоскость 6 x 6 метров при «одном повторе на метр» обязана выглядеть так
    // же, как постоянный повтор 6, — то есть плитка становится свойством МИРА,
    // а не развёртки. Ради этого режим и нужен: растянутый пол больше не надо
    // перенастраивать.
    material->Render.Tiling = MaterialRender::TilingMode::WorldSize;
    material->Render.UVScaleX = material->Render.UVScaleY = 1.0f;
    const double eWorld = edges(Shot(r, *scene));
    std::printf("       кромок: по размеру объекта %.2f\n", eWorld);
    Check(std::fabs(eWorld - e6) < e6 * 0.25,
          "режим «по размеру объекта» считает повтор от масштаба в мире");

    // И растяжение объекта НЕ растягивает плитку: вдвое больший пол получает
    // вдвое больше повторов. У постоянного повтора здесь было бы одно и то же
    // число кромок на объект, то есть вдвое более крупная плитка.
    ball.GetTransform().Scale = {12.0f, 1.0f, 12.0f};
    const double eWorldBig = edges(Shot(r, *scene));
    material->Render.Tiling = MaterialRender::TilingMode::Separate;
    material->Render.UVScaleX = material->Render.UVScaleY = 6.0f;
    const double eFixedBig = edges(Shot(r, *scene));
    std::printf("       кромок на большом полу: по размеру %.2f, постоянный повтор %.2f\n",
                eWorldBig, eFixedBig);
    Check(eWorldBig > eFixedBig * 1.3,
          "растянутый объект не растягивает плитку в режиме «по размеру»");
    ball.GetTransform().Scale = {6.0f, 1.0f, 6.0f};

    // --- СДВИГ РАЗВЁРТКИ ----------------------------------------------------
    // Сдвиг на ПОЛПЛИТКИ меняет картинку: клетки шахматки встают на место
    // соседних. Мерится доля светлого — она у шахматки одна и та же, поэтому
    // сравниваем конкретный участок, а не среднее по кадру.
    material->Render.Tiling = MaterialRender::TilingMode::Separate;
    material->Render.UVScaleX = material->Render.UVScaleY = 4.0f;
    material->Render.UVOffsetX = material->Render.UVOffsetY = 0.0f;
    const Image before = Shot(r, *scene);
    material->Render.UVOffsetX = 0.125f;   // половина клетки при четырёх повторах
    const Image after = Shot(r, *scene);
    // Кадры сравниваются ПОПИКСЕЛЬНО, а не по средней яркости: у шахматки доля
    // светлого от сдвига не меняется вовсе, поэтому среднее одинаково и при
    // работающем сдвиге, и при полностью потерянном.
    double diff = 0.0;
    const size_t n = std::min(before.Pixels.size(), after.Pixels.size());
    for (size_t i = 0; i < n; ++i)
        diff += std::abs((int)before.Pixels[i] - (int)after.Pixels[i]);
    diff = n ? diff / (double)n : 0.0;
    std::printf("       сдвиг развёртки: средняя разница кадров %.2f\n", diff);
    Check(diff > 3.0, "сдвиг развёртки (UVOffset) доходит до шейдера");
    material->Render.UVOffsetX = 0.0f;

    // --- ПО РАЗМЕРУ ОБЪЕКТА НА КУБЕ: ПАРА ОСЕЙ У КАЖДОЙ ГРАНИ СВОЯ ----------
    // Ящик 2 x 2 x 6 при «плитке на два метра»: лицевая грань (+Z) — 2 x 2
    // метра, то есть ОДНА плитка, ровно как постоянный повтор 1 x 1. Прежде
    // одна пара осей на весь объект («два больших измерения» — Y и Z) давала
    // этой грани 1 x 3 плитки: на кубе правильно выглядела лишь одна сторона.
    // Кромки считаются в пятне ЭТОЙ грани (её середина, спроецированная той
    // же камерой), а не по кадру: верх и бок у ящика другого размера.
    ball.Renderer().Ref = MeshRef{MeshRef::Type::Cube};
    ball.Renderer().MeshPtr = ResourceManager::Instance().GetPrimitive(MeshRef::Type::Cube);
    ball.GetTransform().Position = {0.0f, 1.0f, 0.0f};
    ball.GetTransform().Scale = {2.0f, 2.0f, 6.0f};
    const glm::mat4 vp = PerspectiveProj() * TestView();
    auto toScreen = [&](glm::vec3 p) {
        const glm::vec4 c = vp * glm::vec4(p, 1.0f);
        return glm::vec2((c.x / c.w * 0.5f + 0.5f) * kW, (0.5f - c.y / c.w * 0.5f) * kH);
    };
    glm::vec2 lo(1e9f), hi(-1e9f);
    for (float x : {-0.6f, 0.6f})
        for (float y : {0.4f, 1.6f}) {
            const glm::vec2 q = toScreen({x, y, 3.0f});
            lo = glm::min(lo, q);
            hi = glm::max(hi, q);
        }
    auto faceEdges = [&](const Image& img) {
        long long sum = 0;
        long n = 0;
        const int x0 = std::max(1, (int)lo.x), x1 = std::min(img.Width - 1, (int)hi.x);
        const int y0 = std::max(1, (int)lo.y), y1 = std::min(img.Height - 1, (int)hi.y);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const size_t i = ((size_t)y * img.Width + x) * 3;
                sum += std::abs((int)img.Pixels[i] - (int)img.Pixels[i - 3]);
                sum += std::abs((int)img.Pixels[i] - (int)img.Pixels[i - (size_t)img.Width * 3]);
                ++n;
            }
        return n ? (double)sum / (double)n : 0.0;
    };
    material->Render.Tiling = MaterialRender::TilingMode::Separate;
    material->Render.UVScaleX = material->Render.UVScaleY = 1.0f;
    const double eFaceOne = faceEdges(Shot(r, *scene));
    material->Render.UVScaleY = 3.0f;
    const double eFaceThree = faceEdges(Shot(r, *scene));
    material->Render.Tiling = MaterialRender::TilingMode::WorldSize;
    material->Render.UVScaleX = material->Render.UVScaleY = 0.5f;
    const double eFaceWorld = faceEdges(Shot(r, *scene));
    std::printf("       кромок на грани 2x2 ящика 2x2x6: по размеру %.2f, 1x1 %.2f, 1x3 %.2f\n",
                eFaceWorld, eFaceOne, eFaceThree);
    Check(eFaceThree > eFaceOne * 1.3, "пятно грани различает число плиток");
    Check(std::fabs(eFaceWorld - eFaceOne) < std::fabs(eFaceWorld - eFaceThree),
          "режим «по размеру» считает повтор по грани, а не по всему объекту");
    material->Render.Tiling = MaterialRender::TilingMode::Separate;

    ResourceManager::Instance().Clear();
    fs::remove_all(dir, ec);
}

} // namespace

// --- Карта, назначенная ПОСЛЕ загрузки материала ---------------------------
//
// Из отчёта человека: он назначает текстуру в слот материала и получает под
// слотом красное «Не удалось загрузить» — при том, что обложка ЭТОЙ ЖЕ
// текстуры в том же слоте прекрасно видна. Противоречие объясняется просто:
// обложка грузится по ПУТИ, а материал рисуется по УКАЗАТЕЛЮ, и указатель
// собирался ровно один раз — при первой загрузке материала. Дальше путь мог
// меняться сколько угодно: перетаскиванием, кнопкой «Обзор…», очисткой слота,
// скриптом, импортом материалов модели, — а указатель оставался прежним.
//
// Правило «поменял путь — перерезолвь» тут и не сработало: путь через
// перетаскивание его помнил, путь через «Обзор…» — нет.
void TestTextureAssignedAfterLoadReachesTheMaterial() {
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "sage_mat_latetex";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    // Две ЗАМЕТНО разные картинки: по цвету видно, какая из них доехала.
    Image red, blue;
    red.Width = red.Height = 4;
    blue.Width = blue.Height = 4;
    red.Pixels.assign(4 * 4 * 3, 0);
    blue.Pixels.assign(4 * 4 * 3, 0);
    for (int i = 0; i < 4 * 4; ++i) {
        red.Pixels[(size_t)i * 3 + 0] = 220; red.Pixels[(size_t)i * 3 + 1] = 20;
        red.Pixels[(size_t)i * 3 + 2] = 20;
        blue.Pixels[(size_t)i * 3 + 0] = 20; blue.Pixels[(size_t)i * 3 + 1] = 20;
        blue.Pixels[(size_t)i * 3 + 2] = 220;
    }
    const fs::path redFile = dir / "red.png";
    const fs::path blueFile = dir / "blue.png";
    if (!SavePng(redFile.string(), red) || !SavePng(blueFile.string(), blue)) {
        std::printf("       не удалось записать картинки — проверка пропущена\n");
        CountFail();
        return;
    }

    // Материал на диске БЕЗ карт — как только что созданный «New Material».
    const fs::path matFile = dir / "late.sagemat";
    { std::ofstream f(matFile); f << R"({"albedo":[1,1,1],"metallic":0,"roughness":0.8})"; }

    ResourceManager& rm = ResourceManager::Instance();
    std::shared_ptr<Material> mat = rm.GetMaterial(matFile.string());
    Check(mat != nullptr, "материал прочитался");
    if (!mat) { fs::remove_all(dir, ec); return; }
    Check(mat->AlbedoTex == nullptr, "карт у нового материала нет");

    // Ровно то, что делает кнопка «Обзор…»: путь записан в поле материала, и
    // больше ничего.
    mat->TexturePath = redFile.string();
    std::shared_ptr<Material> again = rm.GetMaterial(matFile.string());
    Check(again == mat, "материал тот же самый");
    Check(again->AlbedoTex != nullptr, "назначенная карта доехала до материала");

    // И смена карты на другую — тоже: устаревшим считается любой разошедшийся
    // путь, а не только «был пустым».
    const std::shared_ptr<Texture> first = again->AlbedoTex;
    again->TexturePath = blueFile.string();
    std::shared_ptr<Material> third = rm.GetMaterial(matFile.string());
    Check(third->AlbedoTex != nullptr && third->AlbedoTex != first,
          "смена карты доезжает тоже");

    // Очистка слота — обратная сторона того же: пустой путь обязан снять карту,
    // иначе «Очистить» ничего не делает.
    third->TexturePath.clear();
    Check(rm.GetMaterial(matFile.string())->AlbedoTex == nullptr, "очистка слота снимает карту");

    rm.Clear();
    fs::remove_all(dir, ec);
}


// --- КАЖДАЯ КАРТА МАТЕРИАЛА ДОХОДИТ ДО КАДРА ---------------------------------
//
// Жалоба: «в материалах загружается только albedo, остальные не работают».
// Проверить это одним взглядом нельзя: карта, которая не доехала, не оставляет
// ни ошибки, ни пустого слота — кадр просто выглядит так, будто её и не
// назначали. Поэтому здесь каждая карта проверяется ОТДЕЛЬНО и по своему
// признаку: назначили — кадр обязан измениться именно так, как эта карта
// работает.
//
// Проверок пять, а не одна общая, чтобы по упавшей было видно, КАКАЯ карта
// потерялась: «материал сломался» — это не диагноз.
void TestEveryMapReachesTheFrame(FrameRenderer& r) {
    std::printf("=== Материал: карты, а не только albedo ===\n");
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / "sage_mat_maps";
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    // Однотонная картинка заданного цвета: карты движка читаются из R-канала
    // (metallic/roughness/AO), а albedo и emissive — целиком.
    auto solid = [&](const char* name, int rr, int gg, int bb) {
        Image img;
        img.Width = img.Height = 8;
        img.Pixels.assign((size_t)img.Width * img.Height * 3, 0);
        for (int i = 0; i < img.Width * img.Height; ++i) {
            img.Pixels[(size_t)i * 3 + 0] = (unsigned char)rr;
            img.Pixels[(size_t)i * 3 + 1] = (unsigned char)gg;
            img.Pixels[(size_t)i * 3 + 2] = (unsigned char)bb;
        }
        const std::filesystem::path p = dir / name;
        return SavePng(p.string(), img) ? p.string() : std::string();
    };

    const std::string white = solid("white.png", 255, 255, 255);
    const std::string black = solid("black.png", 8, 8, 8);
    const std::string green = solid("green.png", 20, 220, 20);
    if (white.empty() || black.empty() || green.empty()) {
        std::printf("       картинки не записаны — проверка пропущена\n");
        CountFail();
        return;
    }

    GameObject ball;
    std::unique_ptr<Scene> scene = MakeMaterialScene(ball);
    auto material = std::make_shared<Material>();
    material->Albedo = {1.0f, 1.0f, 1.0f};
    material->Metallic = 1.0f;   // фактор на максимум: карта его УМНОЖАЕТ
    material->Roughness = 1.0f;
    ball.Renderer().MaterialPtr = material;

    ResourceManager& rm = ResourceManager::Instance();
    auto shoot = [&]() {
        rm.ResolveMaterialTextures(*material);
        return BallColor(Shot(r, *scene));
    };
    auto luma = [](const glm::vec3& c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; };

    // --- 1. Albedo: цвет шара становится цветом карты ------------------------
    const glm::vec3 plain = shoot();
    material->TexturePath = green;
    const glm::vec3 withAlbedo = shoot();
    Check(withAlbedo.g > withAlbedo.r + 0.05f && withAlbedo.g > plain.g - 1.0f,
          "albedo-карта красит шар");
    material->TexturePath.clear();

    // --- 2. Metallic: металл при том же свете темнее диэлектрика -------------
    //
    // У металла нет диффузного отражения — он виден только бликом и отражением
    // окружения. Карта с чёрным R гасит металличность до нуля, то есть
    // возвращает диэлектрик; белая оставляет металл.
    material->MetallicMapPath = black;
    const float dielectric = luma(shoot());
    material->MetallicMapPath = white;
    const float metal = luma(shoot());
    std::printf("       metallic: карта чёрная %.3f, белая %.3f\n", dielectric, metal);
    Check(std::abs(dielectric - metal) > 0.02f, "metallic-карта доходит до шейдера");
    material->MetallicMapPath.clear();

    // --- 3. Roughness: гладкое даёт узкий яркий блик, шероховатое — размытый --
    //
    // Мерится ПО САМОМУ ЯРКОМУ пикселю шара, а не по среднему пятну: шероховатость
    // двигает блик, а блик — это десяток пикселей, который в среднем по пятну
    // тонет. Среднее здесь давало разницу в три тысячных и объявляло рабочую
    // карту сломанной.
    //
    // И на МЕТАЛЛЕ: у диэлектрика зеркальная составляющая мала, у металла она
    // единственная, и шероховатость на нём видна во всю силу.
    auto brightest = [&]() {
        const Image img = Shot(r, *scene);
        float best = 0.0f;
        for (int y = (int)(img.Height * 0.30f); y < (int)(img.Height * 0.62f); ++y)
            for (int x = (int)(img.Width * 0.36f); x < (int)(img.Width * 0.64f); ++x) {
                const size_t i = ((size_t)y * img.Width + x) * 3;
                const float l = (0.2126f * img.Pixels[i] + 0.7152f * img.Pixels[i + 1] +
                                 0.0722f * img.Pixels[i + 2]) / 255.0f;
                best = std::max(best, l);
            }
        return best;
    };
    material->Metallic = 1.0f;
    material->RoughnessMapPath = black;
    rm.ResolveMaterialTextures(*material);
    const float smooth = brightest();
    material->RoughnessMapPath = white;
    rm.ResolveMaterialTextures(*material);
    const float rough = brightest();
    std::printf("       roughness: карта чёрная %.3f, белая %.3f (по яркому пикселю)\n", smooth,
                rough);
    Check(std::abs(smooth - rough) > 0.02f, "roughness-карта доходит до шейдера");
    material->RoughnessMapPath.clear();
    material->Metallic = 0.0f;

    // --- 4. AO: затенение умножает непрямой свет ------------------------------
    material->AOMapPath = white;
    const float lit = luma(shoot());
    material->AOMapPath = black;
    const float occluded = luma(shoot());
    std::printf("       AO: карта белая %.3f, чёрная %.3f\n", lit, occluded);
    Check(occluded < lit - 0.002f, "AO-карта затемняет непрямой свет");
    material->AOMapPath.clear();

    // --- 5. Emissive: свечение добавляется поверх освещения -------------------
    const float unlit = luma(shoot());
    material->Emissive = {1.0f, 1.0f, 1.0f};
    material->EmissiveMap = green;
    const glm::vec3 glow = shoot();
    std::printf("       emissive: без карты %.3f, с картой %.3f\n", unlit, luma(glow));
    Check(luma(glow) > unlit + 0.02f && glow.g > glow.r + 0.05f,
          "emissive-карта светится своим цветом");
    material->EmissiveMap.clear();
    material->Emissive = {0.0f, 0.0f, 0.0f};

    // --- 6. Normal: карта разворачивает нормали и меняет затенение ------------
    //
    // Ровная карта (128,128,255) — это «нормаль как есть», и кадр с ней обязан
    // совпасть с кадром без карты. Наклонная — обязан отличаться. Так проверка
    // отличает РАБОТАЮЩУЮ карту от карты, которая просто игнорируется: второе
    // тоже даёт «кадр не изменился».
    const glm::vec3 noNormal = shoot();
    material->NormalMapPath = solid("flat_n.png", 128, 128, 255);
    const glm::vec3 flatNormal = shoot();
    material->NormalMapPath = solid("tilt_n.png", 235, 128, 140);
    const glm::vec3 tiltNormal = shoot();
    std::printf("       normal: без карты %.3f, ровная %.3f, наклонная %.3f\n", luma(noNormal),
                luma(flatNormal), luma(tiltNormal));
    Check(std::abs(luma(flatNormal) - luma(noNormal)) < 0.05f, "ровная normal-карта ничего не меняет");
    Check(std::abs(luma(tiltNormal) - luma(flatNormal)) > 0.01f,
          "наклонная normal-карта меняет затенение");

    rm.Clear();
    std::filesystem::remove_all(dir, ec);
}


static void TestInstancingToggleDrawPaths() {
    auto& config = sage::EngineConfig::Get();
    struct Restore { bool value; ~Restore() { sage::EngineConfig::Get().GpuInstancing = value; } } restore{config.GpuInstancing};
    auto& device = sage::rhi::GraphicsDevice::Get();
    const std::string vertex = R"(#version 330 core
layout(location=0) in vec2 pos;
layout(location=1) in vec2 offset;
layout(location=2) in vec3 tint;
out vec3 color;
void main() { gl_Position=vec4(pos+offset,0,1); color=tint; }
)";
    const std::string fragment = R"(#version 330 core
in vec3 color;
out vec4 result;
void main() { result=vec4(color,1); }
)";
    auto shader = device.CreateShaderProgram(vertex, fragment);
    Check(shader != nullptr, "GPU Instancing: fallback test shader compiles");
    if (!shader) return;
    sage::rhi::VertexLayout layout;
    layout.Stride = 2 * sizeof(float);
    layout.Attributes = {{0, 2, sage::rhi::AttribType::Float, 0}};
    layout.InstanceStride = 5 * sizeof(float);
    layout.InstanceAttributes = {{1, 2, sage::rhi::AttribType::Float, 0},
                                 {2, 3, sage::rhi::AttribType::Float, 2 * sizeof(float)}};
    auto geometry = device.CreateGeometry(layout);
    const float positions[] = {-.2f,-.3f, .2f,-.3f, 0,.3f};
    const unsigned int indices[] = {0,0,0, 0,1,2};
    const float instances[] = {-.5f,0, 1,0,0, .5f,0, 0,1,0};
    geometry->SetVertexData(positions, sizeof(positions), false);
    geometry->SetIndexData(indices, 6, false);
    geometry->SetInstanceData(instances, sizeof(instances));
    Framebuffer target(kW, kH);
    auto draw = [&](int path, bool enabled) {
        config.GpuInstancing = enabled;
        target.Bind();
        device.SetCullMode(sage::rhi::CullMode::Off);
        device.SetBlend(false);
        device.SetDepthTest(false);
        device.SetClearColor(0,0,0,1);
        device.Clear(true, true);
        shader->Use();
        const int before = g_renderStats.DrawCalls;
        if (path == 0) geometry->DrawInstanced(3, 2);
        else if (path == 1) geometry->DrawIndexedInstanced(6, 2);
        else geometry->DrawIndexedInstancedRange(3, 3, 2);
        Check(g_renderStats.DrawCalls - before == (enabled ? 1 : 2),
              "GPU Instancing: every array/indexed/range path switches one batch to two ordinary draws");
        const auto frame = Capture(kW, kH);
        device.BindDefaultFramebuffer();
        return frame;
    };
    for (int path = 0; path < 3; ++path) {
        const auto batched = draw(path, true);
        const auto individual = draw(path, false);
        const auto reenabled = draw(path, true);
        Check(!batched.Empty() && batched.Pixels == individual.Pixels && batched.Pixels == reenabled.Pixels &&
              PatchColor(batched,.24f,.48f,.26f,.52f).r > .9f &&
              PatchColor(batched,.74f,.48f,.76f,.52f).g > .9f,
              "GPU Instancing: both instance attributes and pixels survive off/on without reupload");
    }
    device.SetDepthTest(true);
    device.SetCullMode(sage::rhi::CullMode::Back);
}

// One real mesh, two indexed ranges, two scene instances and independent
// per-object material overrides. Verify pixels, not just a list or batch count.
static void TestSubmeshMaterialAssignments() {
    auto& config = sage::EngineConfig::Get();
    struct Restore { bool value; ~Restore() { sage::EngineConfig::Get().GpuInstancing = value; } } restore{config.GpuInstancing};
    auto& device = sage::rhi::GraphicsDevice::Get();
    const unsigned char redPixel[] = {255,0,0,255}, bluePixel[] = {0,0,255,255}, greenPixel[] = {0,255,0,255};
    auto material = [](const unsigned char* pixel) {
        auto result = std::make_shared<Material>();
        result->Albedo = glm::vec3(1.0f);
        result->Render.Unlit = true;
        result->AlbedoTex = std::make_shared<Texture>(pixel,1,1);
        return result;
    };
    const auto red = material(redPixel), blue = material(bluePixel), green = material(greenPixel);
    std::vector<Vertex> vertices(8);
    const glm::vec3 positions[] = {{-1,-.35f,0},{-.1f,-.35f,0},{-.1f,.35f,0},{-1,.35f,0},
                                   {.1f,-.35f,0},{1,-.35f,0},{1,.35f,0},{.1f,.35f,0}};
    for (int i=0; i<8; ++i) { vertices[i].Position=positions[i]; vertices[i].Normal={0,0,1}; }
    const std::vector<unsigned int> indices = {0,1,2,0,2,3,4,5,6,4,6,7};
    const std::vector<sage::render::Submesh> parts = {{"left",0,6,3},{"right",6,6,1}};
    const auto mesh = std::make_shared<Mesh>(vertices,indices,parts);
    Framebuffer target(kW,kH);
    const glm::vec3 eye(0,0,5);
    const glm::mat4 view=glm::lookAt(eye,glm::vec3(0),glm::vec3(0,1,0));
    const glm::mat4 projection=glm::ortho(-2.0f,2.0f,-2.0f,2.0f,.1f,20.0f);
    auto patch = [](const Image& image, bool right, bool lower) {
        const float x=right ? .63f : .35f, y=lower ? .68f : .30f;
        return PatchColor(image,x,y,x+.02f,y+.02f);
    };
    for (bool enabled : {true,false}) {
        config.GpuInstancing=enabled;
        Scene scene("Submesh materials");
        auto make = [&](const char* name,float y) {
            auto object=scene.CreateObject(name);
            object.Renderer().MeshPtr=mesh;
            object.Renderer().MaterialPtr=green;
            object.Renderer().Slots={{"",red},{"",blue}};
            object.GetTransform().Position.y=y;
            return object;
        };
        auto first=make("First",.75f);
        make("Second",-.75f);
        sage::ecs::RenderBatch batch;
        auto draw = [&] {
            target.Bind();
            device.SetClearColor(0,0,0,1);
            device.SetDepthTest(true);
            device.SetDepthWrite(true);
            device.SetDepthFunc(sage::rhi::DepthFunc::Less);
            device.Clear(true,true);
            batch.RenderColor(scene,view,projection,eye,scene.Lighting,{},0);
            const auto image=Capture(kW,kH);
            device.BindDefaultFramebuffer();
            return image;
        };
        const int before=g_renderStats.DrawCalls;
        const auto initial=draw();
        Check(g_renderStats.DrawCalls-before==(enabled ? 2 : 4),
              "Material slots: two real submeshes batch only when GPU Instancing is enabled");
        Check(patch(initial,false,false).r>.9f && patch(initial,false,true).r>.9f &&
              patch(initial,true,false).b>.9f && patch(initial,true,true).b>.9f,
              "Material slots: each indexed range uses its own assigned material");
        first.Renderer().Slots[0].Ptr=blue;
        first.Renderer().Slots[1].Ptr=red;
        const auto swapped=draw();
        const auto leftA=patch(swapped,false,false), leftB=patch(swapped,false,true);
        Check((leftA.r>.9f && leftB.b>.9f) || (leftA.b>.9f && leftB.r>.9f),
              "Material slots: an object override changes only that instance");
        first.Renderer().Slots[1].Ptr.reset();
        const auto fallback=draw();
        const auto rightA=patch(fallback,true,false), rightB=patch(fallback,true,true);
        Check((rightA.g>.9f && rightB.b>.9f) || (rightA.b>.9f && rightB.g>.9f),
              "Material slots: clearing a slot restores the legacy object material on its range");
        first.Renderer().Slots.clear();
        const auto legacy=draw();
        const auto legacyA=patch(legacy,false,false), legacyB=patch(legacy,false,true);
        Check((legacyA.g>.9f && legacyB.r>.9f) || (legacyA.r>.9f && legacyB.g>.9f),
              "Material slots: a legacy single material still paints the whole mesh");
    }
}

static void TestTerrainPaintRanges() {
    Scene scene("Terrain paint ranges");auto object=scene.CreateObject("Terrain");auto& mr=object.Renderer();
    mr.Ref.type=MeshRef::Type::Terrain;auto& t=mr.Ref.terrain;t.Resolution=4;t.Size=4;t.Validate();
    t.Colors[0]={1,0,0};t.Colors[3]={0,0,1};
    for(int z=0;z<4;++z) for(int x=0;x<4;++x) t.Paint[z*4+x]=t.PaintSecond[z*4+x]=x<2 ? 0 : 3;
    sage::ecs::RefreshTerrainMesh(mr);
    for(auto& slot:mr.Slots) slot.Ptr->Render.Unlit=true;
    Framebuffer target(kW,kH);target.Bind();
    auto& device=sage::rhi::GraphicsDevice::Get();device.SetClearColor(0,0,0,1);
    device.SetDepthTest(true);device.SetDepthWrite(true);device.SetDepthFunc(sage::rhi::DepthFunc::Less);device.Clear(true,true);
    const glm::vec3 eye(0,5,0);
    const auto view=glm::lookAt(eye,glm::vec3(0),glm::vec3(0,0,-1));
    const auto projection=glm::ortho(-2.5f,2.5f,-2.5f,2.5f,.1f,20.0f);
    sage::ecs::RenderBatch batch;batch.RenderColor(scene,view,projection,eye,scene.Lighting,{},0);
    const auto pixels=Capture(kW,kH);
    Check(PatchColor(pixels,.2f,.45f,.3f,.55f).r>.9f && PatchColor(pixels,.7f,.45f,.8f,.55f).b>.9f,
          "Terrain: painted cells render the correct sparse palette ranges");
    // Split every cell along its existing diagonal; sample safely inside each
    // face near the middle of the frame. Both instancing CTest modes run this.
    for(size_t i=0;i<t.Paint.size();++i) {t.Paint[i]=0;t.PaintSecond[i]=3;}
    t.TrianglePaint=true;sage::ecs::RefreshTerrainMesh(mr);
    for(auto& slot:mr.Slots) slot.Ptr->Render.Unlit=true;
    device.Clear(true,true);batch.RenderColor(scene,view,projection,eye,scene.Lighting,{},0);
    const auto split=Capture(kW,kH);
    auto sample=[&](float p) {
        const glm::vec4 clip=projection*view*glm::vec4(p,0,p,1);
        const float x=clip.x*.5f+.5f,y=.5f-clip.y*.5f;
        return PatchColor(split,x-.01f,y-.01f,x+.01f,y+.01f);
    };
    Check(sample(1.0f/3).r>.9f && sample(2.0f/3).b>.9f,
          "Terrain: independently painted triangle faces reach pixels");
    device.BindDefaultFramebuffer();
}

static void TestTexturedInstances() {
    Scene scene("TexturedInstances");
    const unsigned char red[] = {255, 0, 0, 255};
    const unsigned char green[] = {0, 255, 0, 255};
    const unsigned char invisible[] = {255, 0, 0, 0};
    auto material = [](const unsigned char* rgba) {
        auto m = std::make_shared<Material>();
        m->Albedo = glm::vec3(1.0f);
        m->Render.Unlit = true;
        m->AlbedoTex = std::make_shared<Texture>(rgba, 1, 1);
        return m;
    };
    auto shared = material(red);
    auto mesh = ResourceManager::Instance().GetPrimitive(MeshRef::Type::Cube);
    auto cube = [&](Scene& dst, const char* name, glm::vec3 pos, glm::vec3 scale) {
        GameObject obj = dst.CreateObject(name);
        obj.Renderer().Ref = MeshRef{MeshRef::Type::Cube};
        obj.Renderer().MeshPtr = mesh;
        obj.Renderer().MaterialPtr = shared;
        obj.GetTransform().Position = pos;
        obj.GetTransform().Scale = scale;
        return obj;
    };
    cube(scene, "Left", {-1.25f, 0, 0}, {1.0f, 0.7f, 0.6f});
    auto right = cube(scene, "Right", {1.25f, 0, 0}, {0.7f, 1.1f, 0.9f});
    right.GetTransform().Rotation.y = 28.0f;
    cube(scene, "Outside", {40, 0, 0}, glm::vec3(1.0f));

    auto& device = sage::rhi::GraphicsDevice::Get();
    Framebuffer target(kW, kH);
    sage::ecs::RenderBatch batch;
    const glm::vec3 eye(0, 0, 5);
    const glm::mat4 view = glm::lookAt(eye, glm::vec3(0), glm::vec3(0, 1, 0));
    const glm::mat4 proj = glm::ortho(-3.0f, 3.0f, -2.25f, 2.25f, 0.1f, 20.0f);
    auto clearTarget = [&] {
        target.Bind();
        device.SetClearColor(0, 0, 0, 1);
        device.SetDepthTest(true);
        device.SetDepthWrite(true);
        device.SetDepthFunc(sage::rhi::DepthFunc::Less);
        device.Clear(true, true);
    };
    auto capture = [&] {
        Image frame = Capture(kW, kH);
        device.BindDefaultFramebuffer();
        return frame;
    };
    auto draw = [&] {
        clearTarget();
        return batch.RenderColor(scene, view, proj, eye, scene.Lighting, {}, 0);
    };
    auto leftPixel = [](const Image& frame) { return PatchColor(frame, .27f, .47f, .31f, .53f); };
    auto rightPixel = [](const Image& frame) { return PatchColor(frame, .69f, .47f, .73f, .53f); };
    const auto same = draw();
    const auto both = capture();
    Check(same.Drawn == 2 && same.Culled == 1 && same.Batches == 1,
          "Textured instancing: two visible copies, one draw; offscreen copy culled");
    Check(leftPixel(both).r > .7f && rightPixel(both).r > .7f,
          "Textured instancing: both instance transforms reach the GPU");

    right.Renderer().MaterialPtr = material(green);
    const auto split = draw();
    const auto mixed = capture();
    Check(split.Batches == 2 && leftPixel(mixed).r > .7f && rightPixel(mixed).g > .7f,
          "Textured instancing: different materials remain separate");

    right.Renderer().MaterialPtr = shared;
    right.Renderer().Color = glm::vec3(.2f);
    const auto tintedStats = draw();
    const auto tinted = capture();
    Check(tintedStats.Batches == 1 && leftPixel(tinted).r > .7f && rightPixel(tinted).r < .1f,
          "Textured instancing: instance tint remains independent within one batch");
    right.Renderer().Color = glm::vec3(1.0f);
    shared->Opacity = .35f;
    const auto transparentStats = draw();
    const auto transparent = capture();
    Check(transparentStats.Batches == 2 && leftPixel(transparent).r > .2f &&
          leftPixel(transparent).r < .6f && rightPixel(transparent).r > .2f &&
          rightPixel(transparent).r < .6f,
          "Textured instancing: transparent copies use ordered individual draws and opacity");
    shared->Opacity = 1.0f;
    const auto opaqueAgain = draw();
    const auto restored = capture();
    Check(opaqueAgain.Batches == 1 && leftPixel(restored).r > .7f && rightPixel(restored).r > .7f,
          "Textured instancing: opaque pass restores instance mode after transparency");
    shared->Render.AlphaCutoff = .5f;
    // Две копии пишут глубину, пока альфа проходит маску. При нулевой
    // альфе тот же проход не должен закрывать расположенный сзади объект.
    Scene background("DepthCheckBackground");
    auto back = cube(background, "Back", {0, 0, -2}, {5.0f, 2.0f, .3f});
    back.Renderer().MaterialPtr = material(green);
    auto depthCheck = [&] {
        clearTarget();
        batch.RenderDepth(scene, proj * view);
        batch.RenderColor(background, view, proj, eye, background.Lighting, {}, 0);
        return capture();
    };
    const auto blocked = depthCheck();
    shared->AlbedoTex = std::make_shared<Texture>(invisible, 1, 1);
    const auto holes = depthCheck();
    Check(leftPixel(blocked).g < .1f && rightPixel(blocked).g < .1f &&
          leftPixel(holes).g > .7f && rightPixel(holes).g > .7f,
          "Textured instancing: both shadow casters respect the alpha mask");
}

void RunMaterialChecks(FrameRenderer& r) {
    TestInstancingToggleDrawPaths();
    TestSubmeshMaterialAssignments();
    TestTexturedInstances();
    TestTerrainPaintRanges();
    TestMaterialPaintsAndUpdatesLive(r);
    TestEditingByAnotherSpellingReachesTheObject(r);
    TestPbrFactorsReachTheShader(r);
    TestOpacityBlends(r);
    TestSaveReloadKeepsTheLook(r);
    TestEmissiveShows(r);
    TestUnlitIgnoresLight(r);
    TestAlbedoMapAndTiling(r);
    TestTextureAssignedAfterLoadReachesTheMaterial();
    TestEveryMapReachesTheFrame(r);
}

} // namespace sage::rendertest
