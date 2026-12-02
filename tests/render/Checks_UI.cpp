// ---------------------------------------------------------------------------
// Эталонные кадры — ИНТЕРФЕЙС ИГРЫ.
//
// ЗАЧЕМ ИМЕННО КАРТИНКА. Правило новой системы частей — «часть рисует себя в
// прямоугольнике СВОЕГО элемента и не двигает соседей» — проверяемо данными
// только наполовину: тесты видят, что подпись переехала в ребёнка, а вот
// закрасила ли подложка галку целиком, наехал ли значок на текст и осталась ли
// дорожка ползунка тонкой полосой — видно только на пикселях. Ровно эти три
// поломки и были возможны при переходе, и ровно они не роняют ни один
// модульный тест.
//
// Меряются не «похожие картинки», а ЧИСЛА С СМЫСЛОМ: доля закрашенного,
// яркость по колонкам, разница между двумя кадрами. Эталон здесь был бы хуже:
// шрифт и сглаживание у разных драйверов свои, а «галка не закрасила ряд» —
// утверждение, которое от драйвера не зависит.
// ---------------------------------------------------------------------------
#include "Fixture.h"
#include <chrono>
#include <filesystem>
#include <vector>
#include "stb_image_write.h"

#include <cmath>
#include <cstdio>
#include <memory>

#include "sage/core/EngineContext.h"
#include "sage/render/Framebuffer.h"
#include "sage/render/RenderTexture.h"
#include "sage/render/ResourceManager.h"
#include "sage/render/Texture.h"
#include "sage/rhi/GraphicsDevice.h"
#include "sage/scene/Scene.h"
#include "sage/ui/UI.h"
#include "sage/ui/UIDemos.h"
#include "sage/ui/UIPart.h"
#include "sage/ui/UIPresets.h"
#include "sage/ui/UIRenderer.h"
#include "sage/ui/UISceneSystem.h"
#include "sage/ui/components/Interact.h"
#include "sage/ui/components/Layout.h"
#include "sage/ui/components/Visual.h"

#include <filesystem>
#include <utility>
#include <system_error>

namespace sage::rendertest {
namespace {

// Ставит элементу прямоугольник в левом верхнем углу кадра. Вызывается и ПОСЛЕ
// заготовки: заготовка приносит свой прямоугольник (кнопка 200x52 по центру), и
// мерить доли в нём значило бы гадать, где он оказался.
void PlaceTopLeft(Scene& scene, GameObject e, glm::vec2 size);

constexpr int kUiW = 480;
constexpr int kUiH = 270;

// Кадр с интерфейсом сцены на чёрном фоне: фон намеренно чёрный, чтобы
// «закрашено» и «не закрашено» отличались без порогов и подбора.
Image RenderUI(UIRenderer& ui, Scene& scene, int w = kUiW, int h = kUiH) {
    Framebuffer fbo(w, h);
    fbo.Bind();
    sage::rhi::GraphicsDevice& dev = sage::rhi::GraphicsDevice::Get();
    dev.SetClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    dev.Clear(true, true);
    ui.Begin(w, h);
    sage::ui::DrawSceneUI(scene, ui, w, h);
    ui.End();
    Image img = Capture(w, h);
    dev.BindDefaultFramebuffer();
    return img;
}

// Средняя яркость прямоугольника кадра, 0..255.
double Luma(const Image& img, int x0, int y0, int x1, int y1) {
    x0 = std::max(x0, 0); y0 = std::max(y0, 0);
    x1 = std::min(x1, img.Width); y1 = std::min(y1, img.Height);
    if (x1 <= x0 || y1 <= y0) return 0.0;
    double sum = 0.0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const size_t i = ((size_t)y * img.Width + x) * 3;
            sum += 0.299 * img.Pixels[i] + 0.587 * img.Pixels[i + 1] + 0.114 * img.Pixels[i + 2];
        }
    }
    return sum / ((x1 - x0) * (y1 - y0));
}

// Доля заметно закрашенных пикселей прямоугольника.
double Covered(const Image& img, int x0, int y0, int x1, int y1) {
    x0 = std::max(x0, 0); y0 = std::max(y0, 0);
    x1 = std::min(x1, img.Width); y1 = std::min(y1, img.Height);
    if (x1 <= x0 || y1 <= y0) return 0.0;
    int lit = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const size_t i = ((size_t)y * img.Width + x) * 3;
            if (img.Pixels[i] > 12 || img.Pixels[i + 1] > 12 || img.Pixels[i + 2] > 12) ++lit;
        }
    }
    return (double)lit / ((x1 - x0) * (y1 - y0));
}

// Элемент в левом верхнем углу кадра, чтобы прямоугольник кадра и
// прямоугольник элемента совпадали: так измеренные доли читаются прямо, без
// пересчёта координат.
GameObject Screen(Scene& scene, const char* name, glm::vec2 size) {
    GameObject e = scene.CreateObject(name);
    scene.Registry().emplace<sage::ui::Element>(e.Entity(), sage::ui::Element{});
    PlaceTopLeft(scene, e, size);
    return e;
}

void PlaceTopLeft(Scene& scene, GameObject e, glm::vec2 size) {
    sage::ui::Element& t = scene.Registry().get<sage::ui::Element>(e.Entity());
    t.Anchor = UIAnchor::TopLeft;
    t.Mode = sage::ui::Element::Stretch::None;
    t.Position = {0.0f, 0.0f};
    t.Size = size;
}

// --- Галка не закрашивает свой ряд -----------------------------------------
//
// Старая отрисовка при виде «галка» подменяла заливку элемента квадратиком, и
// перенос этого правила в независимые части грозил ровно обратным: подложка
// красит элемент целиком, а квадратик ложится сверху. Ряд 200x36 превратился
// бы в сплошную плашку, на которой подпись не видна.
void CheckToggleDoesNotPaintTheRow(UIRenderer& ui) {
    Scene scene("toggle");
    GameObject e = Screen(scene, "Check", {(float)kUiW, 36.0f});
    Check(sage::ui::ApplyPreset(scene, e.Entity(), "Toggle"), "заготовка применилась");
    PlaceTopLeft(scene, e, {(float)kUiW, 36.0f});
    sage::ui::Range& r = scene.Registry().get<sage::ui::Range>(e.Entity());
    r.Value = 1.0f;   // включена: галочка внутри квадратика
    const Image img = RenderUI(ui, scene);

    // Квадратик — слева, стороной в высоту элемента; подпись-ребёнок стоит за
    // ним (заготовка сдвигает её на 44), остальной ряд обязан быть пуст.
    const double box = Covered(img, 2, 2, 34, 34);
    const double caption = Covered(img, 40, 2, 200, 34);
    const double rest = Covered(img, 220, 2, kUiW - 4, 34);
    std::printf("    галка: квадратик %.2f, подпись %.3f, хвост ряда %.3f\n", box, caption, rest);
    Check(box > 0.5, "галка: квадратик закрашен");
    // Подпись — тонкие штрихи букв, никак не плашка во всю высоту.
    Check(caption > 0.01 && caption < 0.35, "галка: подпись справа от квадратика видна");
    // А дальше подписи — чистый фон: подложка ряд не закрашивает.
    Check(rest < 0.005, "галка: ряд НЕ закрашен подложкой");
}

// --- Значок не наезжает на текст -------------------------------------------
//
// Значок рисуется по центру СВОЕГО элемента. Если бы он остался «квадратиком у
// левого края родителя», подпись-ребёнок, у которой своё поле слева, легла бы
// прямо на него.
void CheckIconAndTextDoNotOverlap(UIRenderer& ui) {
    Scene scene("icon");
    GameObject row = Screen(scene, "Row", {(float)kUiW, 40.0f});

    GameObject iconObj = scene.CreateObject("Icon");
    sage::ui::Element it;
    it.Anchor = UIAnchor::CenterLeft;
    it.Position = {4.0f, 0.0f};
    it.Size = {32.0f, 32.0f};
    scene.Registry().emplace<sage::ui::Element>(iconObj.Entity(), it);
    sage::ui::Icon icon;
    icon.Name = "heart";
    icon.Color = {1.0f, 0.3f, 0.3f, 1.0f};
    scene.Registry().emplace<sage::ui::Icon>(iconObj.Entity(), icon);
    scene.SetParent(iconObj.Entity(), row.Entity());

    GameObject textObj = scene.CreateObject("Text");
    sage::ui::Element tt;
    tt.Anchor = UIAnchor::TopLeft;
    tt.Mode = sage::ui::Element::Stretch::Both;
    tt.Margin = {44.0f, 0.0f, 0.0f, 0.0f};
    scene.Registry().emplace<sage::ui::Element>(textObj.Entity(), tt);
    sage::ui::Label label;
    label.Text = "100 / 100";
    label.Scale = 1.6f;
    label.Horizontal = sage::ui::Label::Align::Start;
    scene.Registry().emplace<sage::ui::Label>(textObj.Entity(), label);
    scene.SetParent(textObj.Entity(), row.Entity());

    const Image img = RenderUI(ui, scene);
    // Значок красный, текст белый: канал зелёного отделяет одно от другого без
    // догадок о форме букв.
    // Закрашенностью, а не средней яркостью: штрихи букв занимают малую долю
    // строки, и средняя яркость подписи заведомо низкая при любом шрифте.
    const double iconCover = Covered(img, 6, 6, 36, 34);
    const double gapCover = Covered(img, 38, 4, 43, 36);
    const double textCover = Covered(img, 46, 4, 200, 36);
    std::printf("    значок+текст: значок %.2f, зазор %.2f, текст %.2f\n", iconCover, gapCover,
                textCover);
    Check(iconCover > 0.15, "значок нарисован");
    Check(textCover > 0.02, "подпись нарисована");
    // Полоса между ними пуста: значит, ничего никуда не наехало.
    Check(gapCover < 0.02, "между значком и подписью пусто");
}

// --- Ползунок остаётся полосой, а не плашкой --------------------------------
void CheckSliderStaysThin(UIRenderer& ui) {
    Scene scene("slider");
    GameObject e = Screen(scene, "Volume", {(float)kUiW, 40.0f});
    Check(sage::ui::ApplyPreset(scene, e.Entity(), "Slider"), "заготовка применилась");
    PlaceTopLeft(scene, e, {(float)kUiW, 40.0f});
    const Image img = RenderUI(ui, scene);

    const double middle = Covered(img, 4, 16, kUiW - 4, 24);
    const double top = Covered(img, 60, 1, kUiW - 60, 8);
    std::printf("    ползунок: дорожка %.2f, верх элемента %.2f\n", middle, top);
    Check(middle > 0.8, "ползунок: дорожка по центру закрашена");
    Check(top < 0.1, "ползунок: верх элемента НЕ закрашен (это не плашка)");
}

// --- Цвет живёт у самой части ------------------------------------------------
//
// Перекрасить ползунок теперь можно его собственным полем. Раньше для этого
// на элемент вешали пустую полосу — правило, которое ниоткуда не следует.
void CheckRangeColourIsItsOwn(UIRenderer& ui) {
    Scene scene("colour");
    GameObject e = Screen(scene, "Volume", {(float)kUiW, 40.0f});
    Check(sage::ui::ApplyPreset(scene, e.Entity(), "Slider"), "заготовка применилась");
    PlaceTopLeft(scene, e, {(float)kUiW, 40.0f});
    sage::ui::Range& r = scene.Registry().get<sage::ui::Range>(e.Entity());
    r.Value = 1.0f;                              // заполнено целиком
    r.Filled.Color = r.Knob.Color = {0.1f, 0.1f, 0.1f, 1.0f};    // тёмное заполнение
    const Image dark = RenderUI(ui, scene);
    r.Filled.Color = r.Knob.Color = {0.2f, 1.0f, 0.4f, 1.0f};    // яркое заполнение
    const Image bright = RenderUI(ui, scene);

    const double a = Luma(dark, 4, 16, kUiW - 4, 24);
    const double b = Luma(bright, 4, 16, kUiW - 4, 24);
    std::printf("    ползунок: тёмный акцент %.1f, яркий %.1f\n", a, b);
    Check(b > a + 20.0, "цвет ползунка меняется его собственным полем");
}

// --- Демо-худ рисуется и не сваливается в кучу -------------------------------
void CheckHudDemoDraws(UIRenderer& ui) {
    Scene scene("hud");
    Check(sage::ui::BuildDemo(scene, "hud") >= 0, "демо-худ собрался");
    // Кадр в ОПОРНОМ разрешении холста: иначе координаты пришлось бы
    // пересчитывать масштабом холста, то есть повторять в тесте ту самую
    // формулу, которую тест и проверяет.
    const Image img = RenderUI(ui, scene, 1920, 1080);

    // Полоса здоровья — в левом верхнем углу (отступ 24, размер 320x34);
    // значок и шкала лежат в РАЗНЫХ прямоугольниках, поэтому закрашено и там,
    // и там.
    const double icon = Covered(img, 30, 30, 56, 52);
    const double bar = Covered(img, 70, 32, 330, 50);
    std::printf("    худ: значок %.2f, шкала %.2f\n", icon, bar);
    Check(icon > 0.15, "худ: значок здоровья нарисован");
    Check(bar > 0.5, "худ: шкала здоровья нарисована рядом, а не под значком");
}

// --- Начертание и свой шрифт надписи ----------------------------------------
//
// Жирный и курсив рисует сам движок (второй оттиск со сдвигом и наклон
// глифов), поэтому проверяется то, что от этого и ждут: жирный кладёт БОЛЬШЕ
// краски, чем обычный, а курсив — столько же, но не в тех же местах. Числами,
// а не эталонным кадром: форма букв зависит от шрифта системы, а «жирнее»
// и «наклонено» — нет.
void CheckFaceMakesTextBolderAndSlanted(UIRenderer& ui) {
    auto draw = [&](sage::ui::Label::Style face) {
        Scene scene("face");
        GameObject e = Screen(scene, "Caption", {(float)kUiW, 40.0f});
        sage::ui::Label label;
        label.Text = "Bold and slanted";
        label.Scale = 3.0f;
        label.Face = face;
        label.Horizontal = sage::ui::Label::Align::Start;
        label.Vertical = sage::ui::Label::Align::Center;
        scene.Registry().emplace<sage::ui::Label>(e.Entity(), label);
        return RenderUI(ui, scene);
    };

    const Image plain = draw(sage::ui::Label::Style::Regular);
    const Image bold = draw(sage::ui::Label::Style::Bold);
    const Image italic = draw(sage::ui::Label::Style::Italic);

    const double inkPlain = Covered(plain, 0, 0, kUiW, 40);
    const double inkBold = Covered(bold, 0, 0, kUiW, 40);
    const double inkItalic = Covered(italic, 0, 0, kUiW, 40);
    std::printf("    начертание: обычный %.4f, жирный %.4f, курсив %.4f\n", inkPlain, inkBold,
                inkItalic);
    Check(inkPlain > 0.002, "надпись нарисована");
    // Жирный — это второй оттиск со сдвигом: краски заметно больше.
    Check(inkBold > inkPlain * 1.15, "жирный кладёт больше краски, чем обычный");
    // Курсив краски добавляет немного (наклон), но САМА КАРТИНКА другая:
    // сравниваем верхнюю полосу строки, куда уезжают наклонённые верхушки.
    const double topPlain = Covered(plain, 0, 8, kUiW, 16);
    const double topItalic = Covered(italic, 0, 8, kUiW, 16);
    std::printf("    курсив: верх строки обычный %.4f, курсив %.4f\n", topPlain, topItalic);
    Check(std::fabs(topItalic - topPlain) > 0.0005, "курсив наклоняет глифы");
}

// Свой шрифт у надписи: берётся ИМЕННО он, а не шрифт интерфейса. Проверяем
// тем, что доступно без второго файла в репозитории, — размером букв: тот же
// текст, набранный своим шрифтом с ВДВОЕ меньшей высотой запекания, обязан
// остаться таким же по размеру на экране (высота запекания — про чёткость
// атласа, а не про кегль), и при этом надпись обязана нарисоваться.
void CheckLabelUsesItsOwnFontFile(UIRenderer& ui) {
    // Шрифт берётся ИЗ РЕПОЗИТОРИЯ (тесты запускаются из его корня — оттуда же
    // им передают tests/render/references): рядом с этим бинарником движковых
    // ассетов нет, а тест обязан работать на настоящем файле, а не на том, что
    // найдётся случайно.
    const std::string path = SAGE_TEST_ROOT "/engine/assets/fonts/sage-default.ttf";
    auto draw = [&](const std::string& font, float bake) {
        Scene scene("font");
        GameObject e = Screen(scene, "Caption", {(float)kUiW, 40.0f});
        sage::ui::Label label;
        label.Text = "Font file";
        label.Scale = 3.0f;
        label.Font = font;
        label.FontPixelHeight = bake;
        label.Horizontal = sage::ui::Label::Align::Start;
        label.Vertical = sage::ui::Label::Align::Center;
        scene.Registry().emplace<sage::ui::Label>(e.Entity(), label);
        return RenderUI(ui, scene);
    };

    // СНАЧАЛА убеждаемся, что файл вообще открылся. Без этой проверки тест
    // был бы пустым: не открывшийся шрифт молча заменяется шрифтом интерфейса,
    // и «надпись нарисована» оказалось бы правдой при полностью сломанной
    // загрузке своих шрифтов.
    const Font* loaded = ui.LoadFont(path);
    Check(loaded != nullptr, "свой шрифт открылся из файла");
    // А несуществующий файл даёт отказ, а не пустой шрифт с нулевыми метриками.
    Check(ui.LoadFont("engine/assets/fonts/no-such-font.ttf") == nullptr,
          "отсутствующий файл шрифта не притворяется загруженным");

    const Image own = draw(path, 48.0f);
    const double ink = Covered(own, 0, 0, kUiW, 40);
    std::printf("    свой шрифт: краска %.4f\n", ink);
    Check(ink > 0.002, "надпись со своим шрифтом нарисована");

    // Та же надпись, запечённая вдвое мельче: на экране тот же кегль (разница
    // только в чёткости), то есть доля краски рядом.
    const Image coarse = draw(path, 24.0f);
    const double inkCoarse = Covered(coarse, 0, 0, kUiW, 40);
    std::printf("    свой шрифт: краска при мелком запекании %.4f\n", inkCoarse);
    Check(inkCoarse > ink * 0.6 && inkCoarse < ink * 1.6,
          "высота запекания меняет чёткость, а не кегль");
}

// --- Фильтрация картинки: меняет РЕЗКОСТЬ, а не размер ----------------------
//
// Жалоба: «фильтрация не работает — ничего не меняется, только картинка на
// пиксель меньше становится». Так и было: резкость съедал общий кэш текстур
// (см. кадровые проверки текстур), а единственным видимым следствием
// переключателя оставалось округление масштаба до целого, которое включалось
// заодно. Проверяем обе стороны развязки: резкость меняется, размер — нет.
void CheckFilteringChangesSharpnessNotSize(UIRenderer& ui) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "sage_ui_filter";
    fs::create_directories(dir, ec);
    const fs::path file = dir / "tiny.png";
    // Шахматка 4x4 из очень крупных клеток: увеличенная до элемента, она
    // показывает разницу фильтраций в чистом виде — сглаживание размывает
    // границы клеток, ближайший сосед оставляет их ступенькой.
    {
        Image tiny;
        tiny.Width = tiny.Height = 4;
        tiny.Pixels.assign((size_t)4 * 4 * 3, 0);
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                const size_t i = ((size_t)y * 4 + x) * 3;
                const unsigned char v = ((x + y) % 2) ? 245 : 20;
                tiny.Pixels[i] = tiny.Pixels[i + 1] = tiny.Pixels[i + 2] = v;
            }
        }
        if (!SavePng(file.string(), tiny)) {
            std::printf("    не удалось записать картинку — проверка пропущена\n");
            CountFail();
            return;
        }
    }

    auto shot = [&](sage::ui::TextureFiltering filtering) {
        Scene scene("filter");
        GameObject e = Screen(scene, "Pic", {160.0f, 160.0f});
        sage::ui::Image img;
        img.Path = file.string();
        img.Filtering = filtering;
        scene.Registry().emplace<sage::ui::Image>(e.Entity(), img);
        return RenderUI(ui, scene);
    };

    const Image smooth = shot(sage::ui::TextureFiltering::Smooth);
    const Image sharp = shot(sage::ui::TextureFiltering::Nearest);

    // Полутона: пиксели, которые не чёрные и не белые, — это и есть размытые
    // границы клеток. У ближайшего соседа их почти нет.
    auto midtones = [](const Image& img) {
        int mid = 0, total = 0;
        for (int y = 4; y < 156; ++y) {
            for (int x = 4; x < 156; ++x) {
                const size_t i = ((size_t)y * img.Width + x) * 3;
                const int v = img.Pixels[i];
                ++total;
                if (v > 60 && v < 200) ++mid;
            }
        }
        return total ? (double)mid / total : 0.0;
    };
    const double midSmooth = midtones(smooth);
    const double midSharp = midtones(sharp);
    std::printf("    фильтрация: полутонов при сглаживании %.3f, при ближайшем соседе %.3f\n",
                midSmooth, midSharp);
    Check(midSmooth > midSharp * 2.0 + 0.01, "фильтрация меняет резкость картинки");

    // А РАЗМЕР — НЕ МЕНЯЕТ. Закрашенная площадь у обоих кадров одна и та же:
    // округление масштаба переехало в свою настройку («Кратный масштаб»).
    const double coverSmooth = Covered(smooth, 0, 0, 160, 160);
    const double coverSharp = Covered(sharp, 0, 0, 160, 160);
    std::printf("    фильтрация: закрашено %.3f и %.3f\n", coverSmooth, coverSharp);
    Check(std::fabs(coverSmooth - coverSharp) < 0.02, "фильтрация не меняет размер картинки");

    // И ТО ЖЕ САМОЕ — У ФАЙЛА С ПРОБЕЛАМИ И КИРИЛЛИЦЕЙ В ИМЕНИ. Наборы
    // спрайтов приезжают именно такими («Basic Charakter Spritesheet.png»), и
    // проверять картинку только на «tiny.png» значит не проверять тот случай,
    // с которым к движку и приходят.
    const fs::path spaced = dir / "Набор спрайтов 16x16.png";
    {
        std::error_code copyEc;
        fs::copy_file(file, spaced, fs::copy_options::overwrite_existing, copyEc);
        if (!copyEc) {
            Scene scene("spaced");
            GameObject e = Screen(scene, "Pic", {160.0f, 160.0f});
            sage::ui::Image img;
            img.Path = spaced.string();
            img.Filtering = sage::ui::TextureFiltering::Nearest;
            scene.Registry().emplace<sage::ui::Image>(e.Entity(), img);
            const double cover = Covered(RenderUI(ui, scene), 0, 0, 160, 160);
            std::printf("    имя с пробелами и кириллицей: закрашено %.3f\n", cover);
            Check(cover > 0.9, "картинка из файла с пробелами в имени рисуется");
        }
    }

    fs::remove_all(dir, ec);
}

// --- Кегль значит то, что написано -------------------------------------------
//
// Жалоба: «размер шрифта становится вдвое больше текущего значения, а когда
// пытаюсь увеличивать — сначала текст подымается, потом скачком становится
// большим». Обе половины — следствия одного: номинал вёрстки (8·кегль) и
// реальная высота строки шрифта расходились, а у резкого шрифта масштаб ещё и
// округлялся до целого, то есть у мелких кеглей не менялся вовсе, а потом
// удваивался.
void CheckFontSizeMatchesTheNumber(UIRenderer& ui) {
    // Высота закрашенного: у строки из заглавных без выносных элементов это
    // высота самих букв, и она обязана расти РОВНО пропорционально кеглю.
    auto textRows = [](const Image& img) {
        int top = -1, bottom = -1;
        for (int y = 0; y < img.Height; ++y) {
            bool lit = false;
            for (int x = 0; x < img.Width && !lit; ++x) {
                const size_t i = ((size_t)y * img.Width + x) * 3;
                lit = img.Pixels[i] > 40;
            }
            if (lit) {
                if (top < 0) top = y;
                bottom = y;
            }
        }
        return std::pair<int, int>(top, bottom);
    };

    auto shot = [&](float size) {
        Scene scene("size");
        GameObject e = Screen(scene, "Caption", {(float)kUiW, (float)kUiH});
        sage::ui::Label label;
        label.Text = "HHHH";
        label.Scale = size;
        label.Horizontal = sage::ui::Label::Align::Center;
        label.Vertical = sage::ui::Label::Align::Center;
        scene.Registry().emplace<sage::ui::Label>(e.Entity(), label);
        return RenderUI(ui, scene);
    };

    const Image small = shot(3.0f);
    const Image big = shot(6.0f);
    const auto rowsSmall = textRows(small);
    const auto rowsBig = textRows(big);
    const double hSmall = rowsSmall.second - rowsSmall.first + 1;
    const double hBig = rowsBig.second - rowsBig.first + 1;
    std::printf("    кегль: высота букв %.0f (размер 3) и %.0f (размер 6)\n", hSmall, hBig);
    Check(hSmall > 4.0 && hBig > 8.0, "текст нарисован при обоих кеглях");
    // Вдвое больший кегль — вдвое более высокие буквы. Ступеней («не менялось,
    // потом удвоилось») здесь быть не должно.
    Check(std::fabs(hBig / std::max(hSmall, 1.0) - 2.0) < 0.25, "кегль меняет размер линейно");
    // И буквы НЕ ВЫШЕ заявленной строки: 8 пикселей на единицу кегля — то, по
    // чему считает вёрстка, и заглавная обязана в неё помещаться.
    Check(hSmall <= 3.0 * 8.0 + 1.0 && hBig <= 6.0 * 8.0 + 1.0,
          "буквы помещаются в заявленную высоту строки");

    // ЦЕНТРИРОВАНИЕ. Оно и «подымало» текст: блок мерили номиналом, а рисовали
    // шрифтом, и промах рос вместе с кеглем.
    const double centerSmall = (rowsSmall.first + rowsSmall.second) * 0.5;
    const double centerBig = (rowsBig.first + rowsBig.second) * 0.5;
    std::printf("    кегль: центр строки %.1f и %.1f (центр элемента %.1f)\n", centerSmall,
                centerBig, kUiH * 0.5);
    // Допуск — пара пикселей, а не «на глаз»: промах центрирования РОС вместе
    // с кеглем, и мягкий допуск пропустил бы ровно то, на что жалуются.
    Check(std::fabs(centerSmall - kUiH * 0.5) < 3.0, "мелкий текст стоит по центру");
    Check(std::fabs(centerBig - kUiH * 0.5) < 3.0, "крупный текст стоит по центру");

    // И ГЛАВНОЕ: заявленная высота строки совпадает с настоящей. Пока они
    // расходились, вёрстка мерила блок одним числом, а рисовала другим —
    // отсюда и «текст подымается», и «размер не тот, что в поле».
    for (float size : {2.0f, 3.5f, 6.0f}) {
        const float nominal = ui.TextHeight(size);
        const float real = ui.LineHeight(size);
        std::printf("    кегль %.1f: заявлено %.2f, у шрифта %.2f\n", size, nominal, real);
        Check(std::fabs(real - nominal) < nominal * 0.02f,
              "высота строки совпадает с заявленной");
    }
}

// --- Резкий шрифт тоже слушается кегля ---------------------------------------
//
// Ровно то, на что жалуются: «размер шрифта становится вдвое больше значения, а
// увеличиваю — сначала текст подымается, потом скачком большим становится». Так
// и было у шрифта с резкой фильтрацией: масштаб глифа округлялся до целого САМ,
// поэтому у мелких кеглей упирался в единицу (то есть стоял на месте и крупнее
// заданного), а на каком-то шаге удваивался. Теперь округление — отдельная
// настройка («Кратный масштаб шрифта»), и по умолчанию его нет.
void CheckSharpFontStillFollowsTheSize(UIRenderer& ui) {
    auto height = [&](float size, bool snap) {
        Scene scene("sharp");
        GameObject e = Screen(scene, "Caption", {(float)kUiW, (float)kUiH});
        sage::ui::Label label;
        label.Text = "HHHH";
        label.Scale = size;
        label.Font = SAGE_TEST_ROOT "/engine/assets/fonts/sage-default.ttf";
        label.FontPixelHeight = 32.0f;
        label.FontFiltering = sage::ui::TextureFiltering::Nearest;
        label.FontSnapPixels = snap;
        label.Horizontal = sage::ui::Label::Align::Center;
        label.Vertical = sage::ui::Label::Align::Center;
        scene.Registry().emplace<sage::ui::Label>(e.Entity(), label);
        const Image img = RenderUI(ui, scene);
        int top = -1, bottom = -1;
        for (int y = 0; y < img.Height; ++y) {
            bool lit = false;
            for (int x = 0; x < img.Width && !lit; ++x) {
                const size_t i = ((size_t)y * img.Width + x) * 3;
                lit = img.Pixels[i] > 40;
            }
            if (lit) { if (top < 0) top = y; bottom = y; }
        }
        return (double)(bottom - top + 1);
    };

    const double h2 = height(2.0f, /*snap=*/false);
    const double h4 = height(4.0f, /*snap=*/false);
    std::printf("    резкий шрифт: высота букв %.0f (размер 2) и %.0f (размер 4)\n", h2, h4);
    Check(h2 > 2.0 && h4 > 4.0, "резкий шрифт нарисован");
    Check(std::fabs(h4 / std::max(h2, 1.0) - 2.0) < 0.3,
          "резкая фильтрация не мешает кеглю меняться");

    // А включённый кратный масштаб — это по-прежнему ступени, и теперь так и
    // задумано: он для шрифтов, нарисованных по пикселям.
    const double snapped2 = height(2.0f, /*snap=*/true);
    const double snapped4 = height(4.0f, /*snap=*/true);
    std::printf("    кратный масштаб: %.0f и %.0f\n", snapped2, snapped4);
    Check(snapped2 > 0.0 && snapped4 > 0.0, "с кратным масштабом текст тоже рисуется");
}

// --- Поворот элемента поворачивает и КАРТИНКУ --------------------------------
//
// Из отчёта: «изображение, именно загруженная картинка, не поворачивается
// вообще». Так и было: поворот применялся к подложке и к буквам, а квад
// картинки складывался из неповёрнутых углов — единственное место, где это
// пропускалось.
void CheckImageRotates(UIRenderer& ui) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "sage_ui_rotate";
    fs::create_directories(dir, ec);
    const fs::path file = dir / "bar.png";
    {
        // Узкая горизонтальная полоса: повернув её на 90°, ни с чем не
        // перепутаешь — она станет вертикальной.
        Image bar;
        bar.Width = 32;
        bar.Height = 8;
        bar.Pixels.assign((size_t)bar.Width * bar.Height * 3, 0);
        for (size_t i = 0; i < bar.Pixels.size(); i += 3) {
            bar.Pixels[i] = 250;
            bar.Pixels[i + 1] = 250;
            bar.Pixels[i + 2] = 250;
        }
        if (!SavePng(file.string(), bar)) {
            std::printf("    не удалось записать картинку — проверка пропущена\n");
            CountFail();
            return;
        }
    }

    auto shot = [&](float degrees) {
        Scene scene("rotate");
        GameObject e = Screen(scene, "Pic", {120.0f, 30.0f});
        sage::ui::Element& box = scene.Registry().get<sage::ui::Element>(e.Entity());
        box.Rotation = degrees;
        sage::ui::Image img;
        img.Path = file.string();
        scene.Registry().emplace<sage::ui::Image>(e.Entity(), img);
        return RenderUI(ui, scene);
    };

    const Image flat = shot(0.0f);
    const Image turned = shot(90.0f);
    // Полоса 120x30 в левом верхнем углу: повёрнутая на 90° она уходит вниз за
    // пределы своей горизонтальной полосы и освобождает её правый конец.
    const double rightFlat = Covered(flat, 90, 2, 118, 28);
    const double rightTurned = Covered(turned, 90, 2, 118, 28);
    const double belowFlat = Covered(flat, 40, 40, 80, 90);
    const double belowTurned = Covered(turned, 40, 40, 80, 90);
    std::printf("    поворот картинки: правый конец %.2f -> %.2f, ниже элемента %.2f -> %.2f\n",
                rightFlat, rightTurned, belowFlat, belowTurned);
    Check(rightFlat > 0.8, "картинка нарисована");
    Check(rightTurned < 0.2, "повёрнутая картинка ушла с прежнего места");
    Check(belowTurned > belowFlat + 0.2, "повёрнутая картинка встала вертикально");

    fs::remove_all(dir, ec);
}

// Картинка в sRGB-формате (холст, собранный кодом, текстура материала) в
// интерфейсе — того же цвета, что её пиксели. Выборка из sRGB-текстуры отдаёт
// линейные значения, а интерфейс пишет в кадр без кодирования: серый 128 без
// обратного перевода выходил примерно 55 — иконки предметов темнели.
void CheckSrgbImageKeepsItsColour(UIRenderer& ui) {
    const int W = 8, H = 8;
    std::vector<unsigned char> px((size_t)W * H * 4);
    for (size_t i = 0; i < px.size(); i += 4) {
        px[i] = 128;
        px[i + 1] = 200;
        px[i + 2] = 60;
        px[i + 3] = 255;
    }
    const std::string name = "rendertest_srgb_probe";
    ResourceManager::Instance().RegisterTexture(
        name, std::make_shared<Texture>(px.data(), W, H, TextureFilter::Nearest, false, /*srgb=*/true));
    Scene scene("srgb");
    GameObject e = Screen(scene, "Pic", {60.0f, 60.0f});
    sage::ui::Image img;
    img.Path = name;
    scene.Registry().emplace<sage::ui::Image>(e.Entity(), img);
    const Image shot = RenderUI(ui, scene);
    const size_t i = ((size_t)30 * shot.Width + 30) * 3;
    const int r = shot.Pixels[i], g = shot.Pixels[i + 1], b = shot.Pixels[i + 2];
    std::printf("    sRGB-картинка в интерфейсе: %d %d %d (ждём 128 200 60)\n", r, g, b);
    Check(std::abs(r - 128) <= 6 && std::abs(g - 200) <= 6 && std::abs(b - 60) <= 6,
          "sRGB-картинка в интерфейсе того же цвета, что её пиксели");
}

// Картинка из съёмки в текстуру ("rt:<имя>") остаётся съёмкой и после того,
// как интерфейс пересинхронизирует картинку элемента. Раньше пересинхронизация
// искала её файлом на диске и подменяла белой заглушкой.
void CheckRenderTextureImageSurvivesResync(UIRenderer& ui) {
    sage::render::RenderTexture* rt = &sage::render::RenderTextureRegistry::Instance().GetOrCreate("rendertest_rt_image", 16, 16);
    Scene scene("rt");
    GameObject e = Screen(scene, "Pic", {40.0f, 40.0f});
    sage::ui::Image img;
    img.Path = "rt:rendertest_rt_image";
    scene.Registry().emplace<sage::ui::Image>(e.Entity(), img);
    RenderUI(ui, scene);
    const auto& after = scene.Registry().get<sage::ui::Image>(e.Entity());
    const auto expected = sage::render::RenderTextureRegistry::Resolve("rt:rendertest_rt_image");
    std::printf("    картинка rt: после синхронизации — %s\n",
                after.Tex && after.Tex == expected ? "съёмка" : "НЕ съёмка");
    Check(rt != nullptr && after.Tex && after.Tex == expected, "картинка rt: остаётся съёмкой");
}

// Съёмка в текстуру хранит ЛИНЕЙНЫЙ цвет сцены, а интерфейс пишет в кадр
// sRGB. Раньше она показывалась как есть: линейные 0.5 выходили 128 вместо
// 188 — превью персонажа темнее и контрастнее самой модели.
void CheckRenderTextureShowsSceneColour(UIRenderer& ui) {
    sage::render::RenderTexture& rt =
        sage::render::RenderTextureRegistry::Instance().GetOrCreate("rendertest_rt_linear", 16, 16);
    rt.Begin(glm::vec4(0.5f, 0.5f, 0.5f, 1.0f));   // «сцена» линейного серого 0.5
    rt.End();
    Scene scene("rt-linear");
    GameObject e = Screen(scene, "Pic", {60.0f, 60.0f});
    sage::ui::Image img;
    img.Path = "rt:rendertest_rt_linear";
    scene.Registry().emplace<sage::ui::Image>(e.Entity(), img);
    const Image shot = RenderUI(ui, scene);
    const size_t i = ((size_t)30 * shot.Width + 30) * 3;
    const int v = shot.Pixels[i];
    std::printf("    съёмка линейного 0.5 в интерфейсе: %d (ждём 188)\n", v);
    Check(std::abs(v - 188) <= 6, "съёмка в текстуру в интерфейсе — цвет сцены, а не сырые линейные значения");
}

} // namespace

// --- Тень и обводка текста ---------------------------------------------------
//
// У стилизованных пиксельных интерфейсов весь текст с тенью на пиксель, цифры
// уровня — в обводке. Раньше это делалось ВТОРОЙ надписью, сдвинутой руками.
// Проверка: белый текст, красная тень со сдвигом и синяя обводка — каждый
// цвет обязан появиться, и только там, где ему место: тень — правее-ниже
// текста, обводка — со всех сторон.
void CheckLabelShadowAndOutline(UIRenderer& ui) {
    auto render = [&](glm::vec2 shadow, float outline) {
        Scene scene("shadow");
        GameObject e = Screen(scene, "Text", {200.0f, 60.0f});
        sage::ui::Label l;
        l.Text = "IIII";
        l.Scale = 5.0f;
        l.Color = {1.0f, 1.0f, 1.0f, 1.0f};
        l.ShadowOffset = shadow;
        l.ShadowColor = {1.0f, 0.0f, 0.0f, 1.0f};
        l.OutlineWidth = outline;
        l.OutlineColor = {0.0f, 0.0f, 1.0f, 1.0f};
        scene.Registry().emplace<sage::ui::Label>(e.Entity(), l);
        return RenderUI(ui, scene);
    };
    auto count = [](const Image& img, int want) {   // 0 — красный, 2 — синий
        int n = 0;
        for (size_t i = 0; i + 2 < img.Pixels.size(); i += 3) {
            const int c[3] = {img.Pixels[i], img.Pixels[i + 1], img.Pixels[i + 2]};
            const int other = want == 0 ? std::max(c[1], c[2]) : std::max(c[0], c[1]);
            if (c[want] > 150 && other < 60) ++n;
        }
        return n;
    };
    const Image plain = render({0.0f, 0.0f}, 0.0f);
    const Image shadowed = render({4.0f, 4.0f}, 0.0f);
    const Image outlined = render({0.0f, 0.0f}, 2.0f);
    std::printf("    тень: красных %d (без тени %d); обводка: синих %d (без неё %d)\n",
                count(shadowed, 0), count(plain, 0), count(outlined, 2), count(plain, 2));
    Check(count(plain, 0) == 0 && count(plain, 2) == 0, "без тени и обводки — только сам текст");
    Check(count(shadowed, 0) > 100, "тень нарисована");
    Check(count(outlined, 2) > 100, "обводка нарисована");
    // Тень — правее и ниже: самый правый красный столбец правее самого
    // правого белого.
    auto rightmost = [](const Image& img, bool red) {
        int best = -1;
        for (int y = 0; y < img.Height; ++y)
            for (int x = 0; x < img.Width; ++x) {
                const size_t i = ((size_t)y * img.Width + x) * 3;
                const bool isRed = img.Pixels[i] > 150 && img.Pixels[i + 1] < 60;
                const bool isWhite = img.Pixels[i] > 200 && img.Pixels[i + 1] > 200 && img.Pixels[i + 2] > 200;
                if (red ? isRed : isWhite) best = std::max(best, x);
            }
        return best;
    };
    Check(rightmost(shadowed, true) >= rightmost(shadowed, false) + 3, "тень сдвинута вправо");
}

// --- Свой вид нажатой кнопки заменяет подложку -------------------------------
//
// Кнопка из набора текстур нарисована трижды: обычная, подсвеченная, нажатая.
// Вид состояния рисуется ЦЕЛИКОМ вместо подложки, а не подкрашивает её.
void CheckPressedLookReplacesFill(UIRenderer& ui) {
    Scene scene("pressed");
    GameObject e = Screen(scene, "Btn", {200.0f, 52.0f});
    Check(sage::ui::ApplyPreset(scene, e.Entity(), "Button"), "заготовка применилась");
    PlaceTopLeft(scene, e, {200.0f, 52.0f});
    // Свои виды состояний — это СВОЁ оформление; у движка состояния подкраской.
    scene.Registry().get<sage::ui::Element>(e.Entity()).Skin = sage::ui::Element::SkinMode::Custom;
    auto& act = scene.Registry().get<sage::ui::Interactable>(e.Entity());
    act.UsePressedLook = true;
    act.PressedLook.Color = {1.0f, 0.0f, 0.0f, 1.0f};
    act.PressedLook.Rounding = 0.0f;
    auto red = [](const Image& img) {
        const size_t i = ((size_t)6 * img.Width + 6) * 3;
        return glm::ivec3(img.Pixels[i], img.Pixels[i + 1], img.Pixels[i + 2]);
    };
    const glm::ivec3 up = red(RenderUI(ui, scene));
    act.Runtime.Pressed = true;
    const glm::ivec3 down = red(RenderUI(ui, scene));
    std::printf("    нажатая кнопка: обычная (%d,%d,%d), нажатая (%d,%d,%d)\n", up.r, up.g, up.b, down.r,
                down.g, down.b);
    Check(up.r < 120, "обычная кнопка — своего цвета");
    Check(down.r > 200 && down.g < 60 && down.b < 60, "нажатая кнопка рисуется своим видом");
}

// --- Девятина: угол своего размера на высоком элементе ------------------------
//
// Картинка 16x16: углы 4x4 красные, края зелёные, середина синяя. На панели
// 200x120 без заданного размера пикселя угол обязан остаться 4x4. Раньше
// масштаб подгонялся под высоту (120/16 = 7.5), и угол раздувался до 30
// пикселей — «девятина не работает».
void CheckNineSliceCornersKeepTheirSize(UIRenderer& ui) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "sage_nineslice_check";
    fs::create_directories(dir);
    std::vector<unsigned char> px(16 * 16 * 4);
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
            const bool edgeX = x < 4 || x >= 12, edgeY = y < 4 || y >= 12;
            unsigned char* d = &px[((size_t)y * 16 + x) * 4];
            d[0] = (edgeX && edgeY) ? 255 : 0;                       // угол — красный
            d[1] = (edgeX != edgeY) ? 255 : 0;                       // край — зелёный
            d[2] = (!edgeX && !edgeY) ? 255 : 0;                     // середина — синяя
            d[3] = 255;
        }
    const std::string file = (dir / "frame.png").string();
    stbi_write_png(file.c_str(), 16, 16, 4, px.data(), 16 * 4);

    Scene scene("nine");
    GameObject e = Screen(scene, "Frame", {200.0f, 120.0f});
    auto& fill = scene.Registry().emplace<sage::ui::Fill>(e.Entity());
    fill.Color = {1, 1, 1, 1};
    fill.Texture = file;
    fill.Fit = (int)sage::ui::Image::Mode::NineSlice;
    fill.SliceBorder = {4, 4, 4, 4};
    fill.Filtering = sage::ui::TextureFiltering::Nearest;
    const Image img = RenderUI(ui, scene);
    auto at = [&](int x, int y) {
        const size_t i = ((size_t)y * img.Width + x) * 3;
        return glm::ivec3(img.Pixels[i], img.Pixels[i + 1], img.Pixels[i + 2]);
    };
    const glm::ivec3 corner = at(1, 1), topEdge = at(12, 1), leftEdge = at(1, 12), mid = at(100, 60);
    std::printf("    девятина: угол (%d,%d,%d), верхний край (%d,%d,%d), середина (%d,%d,%d)\n", corner.r,
                corner.g, corner.b, topEdge.r, topEdge.g, topEdge.b, mid.r, mid.g, mid.b);
    Check(corner.r > 200 && corner.g < 60, "девятина: угол нарисован");
    Check(topEdge.g > 200 && topEdge.r < 60, "девятина: в 12 пикселях от угла уже край, а не угол");
    Check(leftEdge.g > 200 && leftEdge.r < 60, "девятина: угол не растянут по высоте");
    Check(mid.b > 200, "девятина: середина растянута");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

// --- Оформление движка не слушает «своих» чисел --------------------------------------
//
// В оформлении движка скругление, рамку и тень задаёт тема: у панели со
// скруглением 0 в своих полях угол всё равно скруглён. Переход на своё
// оформление запекает вид движка — элемент на экране не меняется.
void CheckEngineSkinOwnsTheShape(UIRenderer& ui) {
    Scene scene("skin");
    GameObject e = Screen(scene, "Panel", {200.0f, 100.0f});
    Check(sage::ui::ApplyPreset(scene, e.Entity(), "Panel"), "заготовка применилась");
    PlaceTopLeft(scene, e, {200.0f, 100.0f});
    auto& reg = scene.Registry();
    // Оформление движка — у подложки (Appearance: Image); у формы его нет.
    reg.remove<sage::ui::Shape>(e.Entity());
    reg.emplace_or_replace<sage::ui::Fill>(e.Entity());
    reg.get<sage::ui::Fill>(e.Entity()).Rounding = 0.0f;
    reg.get<sage::ui::Fill>(e.Entity()).ShadowSize = 0.0f;
    const double engineCorner = Covered(RenderUI(ui, scene), 0, 0, 2, 2);
    sage::ui::BakeEngineSkin(reg, e.Entity());
    reg.get<sage::ui::Element>(e.Entity()).Skin = sage::ui::Element::SkinMode::Custom;
    const double bakedCorner = Covered(RenderUI(ui, scene), 0, 0, 2, 2);
    reg.get<sage::ui::Fill>(e.Entity()).Rounding = 0.0f;
    const double squareCorner = Covered(RenderUI(ui, scene), 0, 0, 2, 2);
    std::printf("    оформление: угол движка %.2f, после запекания %.2f, своё без скругления %.2f\n",
                engineCorner, bakedCorner, squareCorner);
    Check(engineCorner < 0.5, "оформление движка скругляет угол само");
    Check(bakedCorner < 0.5, "запекание сохраняет вид движка");
    Check(squareCorner > 0.5, "своё оформление слушает своё скругление");
}

static void TestSpriteTextureGenerations() {
    namespace fs = std::filesystem;
    using namespace sage::assets;
    const auto dir = fs::temp_directory_path() / ("sage-sprite-gpu-" + AssetGuid::Generate().ToString());
    fs::create_directories(dir);
    const auto sheetFile = dir / "atlas.png.sagesheet";
    const auto image = (dir / "atlas.png").string();
    unsigned char pixels[] = {255, 0, 0, 255, 0, 0, 255, 255};
    Check(stbi_write_png(image.c_str(), 2, 1, 4, pixels, 8) != 0, "write a sprite image");
    SpriteSheet sheet;
    sheet.Set(SpriteRegion("sprite", {0, 0, 2, 1}));
    std::string error;
    Check(sheet.SaveFile(sheetFile.string(), error), "write a sprite sheet");
    AssetDatabase database;
    database.ScanProject(dir.string());
    ResourceManager resources(database);
    SpriteRef ref{database.GuidOf("atlas.png.sagesheet"), sheet.Find("sprite")->Id()};
    const auto first = resources.ResolveSpriteTexture(ref);
    const auto repeated = resources.ResolveSpriteTexture(ref);
    const auto smooth = resources.ResolveSpriteTexture(ref, TextureFilter::Bilinear);
    Check(first && repeated && smooth && first.Image == repeated.Image && first.Image != smooth.Image,
          "sprite texture reuses identical sampling and separates variants");
    sheet.SetRect(0, {0, 0, 1, 1});
    Check(sheet.SaveFile(sheetFile.string(), error), "write updated sprite metadata");
    resources.NotifySpriteChanged(ref.Asset);
    Check(resources.ReloadChangedAssets() > 0, "reload a changed sprite document");
    const auto metadata = resources.ResolveSpriteTexture(ref);
    Check(metadata && metadata.Data.Resource != first.Data.Resource && metadata.Image == first.Image,
          "sprite metadata revision reuses its unchanged image");
    const unsigned char replacement[] = {0, 255, 0, 255};
    const auto previousStamp = fs::last_write_time(image);
    Check(stbi_write_png(image.c_str(), 1, 1, 4, replacement, 4) != 0, "replace sprite pixels");
    // The old and new PNGs can have the same byte size. Some filesystems
    // report the two writes in the same timestamp tick.
    fs::last_write_time(image, previousStamp + std::chrono::seconds(2));
    const auto newer = resources.ResolveSpriteTexture(ref);
    Check(newer && first && newer.Image != first.Image && first.Image->Width() == 2 && newer.Image->Width() == 1,
          "sprite image replacement preserves held GPU generations");
    resources.ForgetProjectAssets();
    const auto reopened = resources.ResolveSpriteTexture(ref);
    Check(reopened && reopened.Image != newer.Image, "asset cache is cleared when the project closes");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

static void CheckLinkedUISprites() {
    namespace fs = std::filesystem;
    namespace ui = sage::ui;
    using namespace sage::assets;
    sage::ScopedEngineContext context;
    const auto dir = fs::temp_directory_path() / ("sage-ui-sprite-" + AssetGuid::Generate().ToString());
    fs::create_directories(dir);
    struct Cleanup {
        fs::path Dir;
        ~Cleanup() { std::error_code error; fs::remove_all(Dir, error); }
    } cleanup{dir};
    const auto path = (dir / "atlas.png").string();

    unsigned char rgba[8 * 8 * 4]{};
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            auto* p = rgba + (y * 8 + x) * 4;
            p[y < 4 ? 0 : 2] = 255;
            p[3] = x < 4 || y < 2 || y >= 6 ? 255 : 0;
        }
    Check(stbi_write_png(path.c_str(), 8, 8, 4, rgba, 32) != 0, "linked UI writes its atlas");
    SpriteSheet sheet;
    sheet.Set(SpriteRegion("frame_1", {0, 0, 4, 4}));
    sheet.Set(SpriteRegion("frame_2", {0, 4, 4, 4}));
    sheet.Set(SpriteRegion("mask", {4, 0, 4, 4}));
    sheet.SequenceFromPrefix("cycle", "frame_", 4);
    std::string error;
    Check(sheet.SaveFile(SpriteSheet::SidecarPath(path), error), "linked UI writes its sheet");
    auto& assets = AssetDatabase::Instance();
    assets.ScanProject(dir.string());
    const auto guid = assets.GuidOf("atlas.png.sagesheet");
    const SpriteRef region{guid, sheet.Find("frame_1")->Id()};
    const SpriteRef maskRegion{guid, sheet.Find("mask")->Id()};
    const SpriteRef sequence{guid, sheet.FindSequence("cycle")->Id(), SpriteRef::Kind::Sequence};

    Scene scene("linked sprite UI");
    auto& reg = scene.Registry();
    const auto add = [&](const char* name, float x) {
        auto object = Screen(scene, name, {24, 24});
        auto& element = reg.get<ui::Element>(object.Entity());
        element.Position = {x, 0};
        element.Skin = ui::Element::SkinMode::Custom;
        return object;
    };
    auto& image = reg.emplace<ui::Image>(add("Image", 0).Entity());
    image.SpriteRef = region;
    image.Filtering = TextureFiltering::Nearest;
    auto& fill = reg.emplace<ui::Fill>(add("Look", 30).Entity());
    fill.Color = glm::vec4(1);
    fill.SpriteRef = region;
    fill.Filtering = TextureFiltering::Nearest;

    auto button = add("Button", 60);
    reg.emplace<ui::Fill>(button.Entity());
    auto& state = reg.emplace<ui::Interactable>(button.Entity());
    state.UsePressedLook = true;
    state.Runtime.Pressed = true;
    state.PressedLook.Color = glm::vec4(1);
    state.PressedLook.SpriteRef = sequence;
    state.PressedLook.Filtering = TextureFiltering::Nearest;

    auto parent = add("Mask", 90);
    auto& mask = reg.emplace<ui::Mask>(parent.Entity());
    mask.Form = ui::Mask::Shape::Image;
    mask.SpriteRef = maskRegion;
    mask.Filtering = TextureFiltering::Nearest;
    auto child = add("Masked", 0);
    scene.SetParent(child.Entity(), parent.Entity());
    auto& white = reg.emplace<ui::Fill>(child.Entity());
    white.Color = glm::vec4(1);

    const auto channel = [](const Image& frame, int x, int y, int c) {
        return frame.Pixels[(size_t(y) * frame.Width + x) * 3 + c];
    };
    UIRenderer renderer;
    const auto before = RenderUI(renderer, scene);
    Check(channel(before, 12, 5, 0) > 220 && channel(before, 42, 5, 0) > 220 &&
          channel(before, 72, 5, 0) > 220, "Image, Look and a button sequence share the atlas top row");
    Check(channel(before, 102, 5, 0) > 220 && channel(before, 102, 20, 0) < 20,
          "mask samples the top half of its referenced atlas region");

    Check(sheet.Rename("frame_1", "renamed"), "rename a live atlas region");
    sheet.SetRect(0, {0, 4, 4, 4});
    sheet.SetRect(2, {4, 4, 4, 4});
    Check(sheet.SaveFile(SpriteSheet::SidecarPath(path), error), "move live atlas regions");
    ResourceManager::Instance().NotifySpriteChanged(guid);
    const auto after = RenderUI(renderer, scene);
    Check(channel(after, 12, 5, 2) > 220 && channel(after, 42, 5, 2) > 220 &&
          channel(after, 72, 5, 2) > 220, "Image, Look and sequence repaint on sprite save after rename");
    Check(channel(after, 102, 5, 0) < 20 && channel(after, 102, 20, 0) > 220,
          "same mask reference follows the new coordinates on save");
}

void RunUIChecks() {
    CheckLinkedUISprites();
    TestSpriteTextureGenerations();
    std::printf("\n--- Интерфейс игры ---\n");
    UIRenderer ui;
    CheckToggleDoesNotPaintTheRow(ui);
    CheckIconAndTextDoNotOverlap(ui);
    CheckSliderStaysThin(ui);
    CheckRangeColourIsItsOwn(ui);
    CheckHudDemoDraws(ui);
    CheckFaceMakesTextBolderAndSlanted(ui);
    CheckLabelUsesItsOwnFontFile(ui);
    CheckFilteringChangesSharpnessNotSize(ui);
    CheckFontSizeMatchesTheNumber(ui);
    CheckSharpFontStillFollowsTheSize(ui);
    CheckImageRotates(ui);
    CheckSrgbImageKeepsItsColour(ui);
    CheckRenderTextureImageSurvivesResync(ui);
    CheckRenderTextureShowsSceneColour(ui);
    CheckLabelShadowAndOutline(ui);
    CheckPressedLookReplacesFill(ui);
    CheckNineSliceCornersKeepTheirSize(ui);
    CheckEngineSkinOwnsTheShape(ui);
}

} // namespace sage::rendertest
