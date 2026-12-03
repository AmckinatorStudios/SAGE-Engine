// Шрифт-картинка: ширины символов читаются по пикселям сетки 16×16.
#include "TestFramework.h"

#include <vector>
#include <cmath>
#include <filesystem>
#include "sage/rhi/GraphicsDevice.h"

#include "sage/render/Font.h"

namespace {
// Картинка 128×128 (ячейка 8): в ячейке n закрашены столбцы 0..cols-1.
std::vector<unsigned char> Sheet(int cell, int cols, int size = 128) {
    std::vector<unsigned char> px((size_t)size * size * 4, 0);
    const int cw = size / 16;
    const int cx = (cell % 16) * cw, cy = (cell / 16) * cw;
    for (int y = 0; y < cw; ++y)
        for (int x = 0; x < cols; ++x) {
            unsigned char* p = &px[((size_t)(cy + y) * size + cx + x) * 4];
            p[0] = p[1] = p[2] = p[3] = 255;
        }
    return px;
}
} // namespace

TEST(ImageFont_width_from_last_filled_column) {
    // «A» нарисована в 5 столбцах из 8: шаг — 5 + 1 промежуток.
    std::vector<unsigned char> px = Sheet('A', 5);
    std::vector<int> u = ImageFontUnits(px.data(), 128, 128);
    CHECK_EQ(u['A'], 6);
    // Пробел пуст, но шаг у него есть (4); пустая ячейка — символа нет.
    CHECK_EQ(u[' '], 4);
    CHECK_EQ(u['B'], 0);
}

TEST(ImageFont_width_scales_to_eight_pixel_units) {
    // Ячейка 16 (картинка 256): 10 столбцов рисунка — 5 единиц сетки на 8, + 1.
    std::vector<unsigned char> px = Sheet('W', 10, 256);
    std::vector<int> u = ImageFontUnits(px.data(), 256, 256);
    CHECK_EQ(u['W'], 6);
}

TEST(TrueType_missing_glyphs_in_shorter_ranges_keep_fallback_and_metrics) {
    struct DeviceScope {
        std::unique_ptr<sage::rhi::GraphicsDevice> Device = sage::rhi::GraphicsDevice::Create(sage::rhi::Backend::Null);
        DeviceScope() {Device->Init(nullptr);sage::rhi::GraphicsDevice::SetCurrent(Device.get());}
        ~DeviceScope() {sage::rhi::GraphicsDevice::SetCurrent(nullptr);}
    } device;
    const auto path=std::filesystem::path(SAGE_TEST_DATA_DIR).parent_path().parent_path()/"engine/assets/fonts/sage-default.ttf";
    for(float size : {24.0f,48.0f}) {
        auto font=Font::Load(path.string(),size);
        CHECK_TRUE(font->HasGlyph('A'));CHECK_TRUE(font->HasGlyph('?'));CHECK_TRUE(font->HasGlyph(0x410));
        CHECK_TRUE(std::isfinite(font->MeasureWidth("A",1)));
        CHECK_NEAR(font->MeasureWidth("\xf4\x8f\xbf\xbf",1),font->MeasureWidth("?",1),.00001f);
        // Load/lay out every character of the short final punctuation range,
        // including missing glyphs: those use '?' rather than a foreign range index.
        for(unsigned cp=0x2010;cp<=0x2027;++cp) {
            std::string text;
            text+=(char)(0xe0|(cp>>12));text+=(char)(0x80|((cp>>6)&63));text+=(char)(0x80|(cp&63));
            CHECK_TRUE(std::isfinite(font->MeasureWidth(text,1)));
            if(!font->HasGlyph(cp)) CHECK_NEAR(font->MeasureWidth(text,1),font->MeasureWidth("?",1),.00001f);
        }
    }
}
