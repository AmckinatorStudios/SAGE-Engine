#include "sage/render/Material.h"
#include "sage/core/AtomicFile.h"
#include "sage/core/FormatVersion.h"

#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include "sage/assets/Pack.h"

#include <stdexcept>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

// Формат .sagemat: цвета — массивы [r,g,b] (как в create-шаблоне редактора).
static json Vec3ToJson(const glm::vec3& v) { return json::array({v.x, v.y, v.z}); }

static glm::vec3 Vec3FromJson(const json& j, glm::vec3 fallback) {
    if (!j.is_array() || j.size() < 3) return fallback;
    return glm::vec3(j[0].get<float>(), j[1].get<float>(), j[2].get<float>());
}

// Единственный источник правды о свойствах рендера. Читатель, писатель и
// инспектор ходят СЮДА, а не держат по своему списку: три списка, которые
// обязаны совпадать, — это три места, где они однажды разойдутся.
namespace {
// Значения списка отсечения: как пишутся в файл и как называются в инспекторе.
// Порядок обязан совпадать с CullFaces.
const char* const kTilingKeys[] = {"uniform", "separate", "worldSize"};
const char* const kTilingLabels[] = {"Общий", "По осям", "По размеру объекта"};
const char* const kFilterKeys[] = {"smooth", "nearest"};
const char* const kFilterLabels[] = {"Сглаживание", "Ближайший пиксель"};
const char* const kBlendKeys[] = {"alpha", "additive", "modulate2x"};
const char* const kBlendLabels[] = {"Обычное", "Сложение", "Умножение ×2"};
const char* const kCullKeys[] = {"back", "front", "none"};
const char* const kCullLabels[] = {"Задние", "Передние", "Не отсекать"};
} // namespace

const std::vector<MaterialRenderField>& MaterialRenderFields() {
    static const std::vector<MaterialRenderField> fields = {
        {"cull", "Отсечение граней", MaterialRenderField::Kind::Enum,
         MaterialRenderField::Group::Render, nullptr, nullptr, 0.0f, 0.0f,
         "Какие грани НЕ рисуются.\n"
         "«Задние» — обычный случай: внутренностей замкнутого тела не видно,\n"
         "и платить за них нечем.\n"
         "«Передние» — для модели, вывернутой наизнанку экспортом, и для\n"
         "комнаты, в которую смотрят изнутри коробки.\n"
         "«Не отсекать» — двусторонний материал: стекло, листва, трава.",
         [](const MaterialRender& r) { return (int)r.Cull; },
         [](MaterialRender& r, int v) { r.Cull = (CullFaces)v; },
         kCullKeys, kCullLabels, 3},
        {"blend", "Смешение", MaterialRenderField::Kind::Enum,
         MaterialRenderField::Group::Transparency, nullptr, nullptr, 0.0f, 0.0f,
         "Как полупрозрачная поверхность ложится на то, что за ней.\n"
         "«Обычное» — цвет поверх с прозрачностью.\n"
         "«Сложение» — цвет прибавляется к фону: свет, огонь, искры, светила.\n"
         "Чёрное при сложении исчезает, яркое на ярком становится белым.\n"
         "«Умножение ×2» — фон умножается на удвоенный цвет: серое не меняет\n"
         "фон, тёмное затемняет. Узор поверх поверхности: трещины, пятна.",
         [](const MaterialRender& r) { return (int)r.Blend; },
         [](MaterialRender& r, int v) { r.Blend = (MaterialRender::Blending)v; },
         kBlendKeys, kBlendLabels, 3},
        {"depthBias", "Смещение глубины", MaterialRenderField::Kind::Float,
         MaterialRenderField::Group::Render, nullptr, &MaterialRender::DepthBias, -10.0f, 10.0f,
         "Сдвиг глубины к камере (минус) или от неё — для слоя, лежащего\n"
         "прямо на другой поверхности (трещины, надписи, следы): без него\n"
         "слой мерцает. Обычно −1…−3. Действует на прозрачные материалы."},
        {"planarReflectivity", "Плоское отражение", MaterialRenderField::Kind::Float,
         MaterialRenderField::Group::Render, nullptr, &MaterialRender::PlanarReflectivity,
         0.0f, 1.0f,
         "Насколько поверхность пользуется плоским отражением сцены.\n"
         "0 — не пользуется, 1 — зеркало. Не выводится из шероховатости:\n"
         "гладкий шар тоже гладкий, но плоскости он не принадлежит."},
        {"alphaCutoff", "Порог отсечения", MaterialRenderField::Kind::Float,
         MaterialRenderField::Group::Transparency, nullptr, &MaterialRender::AlphaCutoff, 0.0f, 1.0f,
         "Пиксель с альфой ниже порога не рисуется вовсе.\n"
         "0 — режима нет: альфа текстуры не смотрится.\n"
         "Нужен листве, траве, решёткам — всему, что вырезано альфой:\n"
         "полупрозрачный проход там даёт мерцание и просвет друг сквозь друга."},
        {"translucency", "Просвечивание", MaterialRenderField::Kind::Float,
         MaterialRenderField::Group::Render, nullptr, &MaterialRender::Translucency, 0.0f, 1.0f,
         "Сколько солнечного света проходит сквозь поверхность на сторону зрителя.\n"
         "0 — обычная поверхность. Листва и трава — 0.4–0.7: лист, повёрнутый\n"
         "к солнцу изнанкой, светится, а не чернеет, и крона выглядит сочной.\n"
         "Бумага, ткань, лепестки — поменьше."},
        {"unlit", "Без освещения", MaterialRenderField::Kind::Bool,
         MaterialRenderField::Group::Render, &MaterialRender::Unlit, nullptr, 0.0f, 1.0f,
         "Цвет как есть, без света и теней: мультяшная заливка, экраны,\n"
         "подсказки в мире. Модели в стиле «тун» приносят его из файла."},
        {"filtering", "Фильтрация", MaterialRenderField::Kind::Enum,
         MaterialRenderField::Group::Textures,
         nullptr, nullptr, 0.0f, 0.0f,
         "Как выглядит текстура вблизи, когда один её пиксель занимает много.\n"
         "Сглаживание — для фотографий и рисованного «вживую».\n"
         "Ближайший пиксель — чёткие квадраты: текстуры, нарисованные по пикселю.\n"
         "Действует на все карты материала сразу.",
         [](const MaterialRender& r) { return (int)r.Filter; },
         [](MaterialRender& r, int v) { r.Filter = (MaterialRender::Filtering)v; },
         kFilterKeys, kFilterLabels, 2},
        {"tilingMode", "Режим повтора", MaterialRenderField::Kind::Enum,
         MaterialRenderField::Group::Textures,
         nullptr, nullptr, 0.0f, 0.0f,
         "Общий — одно число на обе оси (песок, штукатурка: направления нет).\n"
         "По осям — отдельно ширина и высота (доски, кладка, обои).\n"
         "По размеру объекта — повторов НА МЕТР: плитка остаётся одного\n"
         "физического размера, как бы объект ни растягивали.",
         [](const MaterialRender& r) { return (int)r.Tiling; },
         [](MaterialRender& r, int v) { r.Tiling = (MaterialRender::TilingMode)v; },
         kTilingKeys, kTilingLabels, 3},
        {"uvScaleX", "Повтор по X", MaterialRenderField::Kind::Float,
         MaterialRenderField::Group::Textures, nullptr, &MaterialRender::UVScaleX, 0.001f, 512.0f,
         "Сколько раз текстура укладывается по ширине развёртки.\n"
         "Развёртка примитивов — 0..1 на грань, поэтому без повтора\n"
         "картинка на большом объекте растягивается на всю его длину."},
        {"uvScaleY", "Повтор по Y", MaterialRenderField::Kind::Float,
         MaterialRenderField::Group::Textures, nullptr, &MaterialRender::UVScaleY, 0.001f, 512.0f,
         "То же по высоте. Отдельно от X: у стены 4 x 2.5 метра равный\n"
         "повтор по осям растянул бы кладку."},
        {"uvOffsetX", "Сдвиг по X", MaterialRenderField::Kind::Float,
         MaterialRenderField::Group::Textures, nullptr, &MaterialRender::UVOffsetX, -64.0f, 64.0f,
         "Сдвиг развёртки в долях текстуры. Шов плитки попадает в середину\n"
         "стены — подвинуть рисунок дешевле, чем переделывать геометрию."},
        {"uvOffsetY", "Сдвиг по Y", MaterialRenderField::Kind::Float,
         MaterialRenderField::Group::Textures, nullptr, &MaterialRender::UVOffsetY, -64.0f, 64.0f,
         "То же по вертикали."},
    };
    return fields;
}

const char* TilingModeKey(MaterialRender::TilingMode mode) {
    const int i = std::clamp((int)mode, 0, 2);
    return kTilingKeys[i];
}

bool TilingModeFromKey(const std::string& key, MaterialRender::TilingMode& out) {
    for (int i = 0; i < 3; ++i) {
        if (key == kTilingKeys[i]) {
            out = (MaterialRender::TilingMode)i;
            return true;
        }
    }
    return false;
}

glm::vec3 WorldScaleOf(const glm::mat4& model) {
    return {glm::length(glm::vec3(model[0])), glm::length(glm::vec3(model[1])),
            glm::length(glm::vec3(model[2]))};
}

glm::vec2 BaseTiling(const MaterialRender& render) {
    // Одно число на обе оси — берётся X: он же и показан в инспекторе, когда
    // режим общий. Второе поле при этом не трогается, чтобы возврат к режиму
    // «по осям» вернул подобранную пару, а не единицу.
    if (render.Tiling == MaterialRender::TilingMode::Uniform) return {render.UVScaleX, render.UVScaleX};
    return {render.UVScaleX, render.UVScaleY};
}

glm::vec2 TilingFactor(const MaterialRender& render, const glm::vec3& worldScale,
                       const glm::vec3& localNormal) {
    const glm::vec2 base = BaseTiling(render);
    if (render.Tiling != MaterialRender::TilingMode::WorldSize) return base;
    // Ноль в масштабе (сплющенный объект) не должен схлопнуть развёртку в одну
    // точку: там текстуры всё равно не видно, а деление на ноль ушло бы в
    // шейдер числом NaN и покрасило бы объект в чёрное.
    const glm::vec3 s = glm::max(glm::abs(worldScale), glm::vec3(0.0001f));
    // Доли осей по нормали: у грани куба одна из них единица, и пара осей
    // выходит ровно её. У скруглённых форм (сфера, цилиндр) доли плавно
    // перетекают, и шва на стыке «чужих» пар нет.
    glm::vec3 w = glm::abs(localNormal);
    w /= glm::max(w.x + w.y + w.z, 0.0001f);
    const glm::vec2 face = w.x * glm::vec2(s.z, s.y) + w.y * glm::vec2(s.x, s.z) + w.z * glm::vec2(s.x, s.y);
    return base * face;
}

namespace {
// Материал: версии у файла не было вовсе. Файлы без номера — версия 1
// (так они и читались); с этого момента номер пишется и проверяется.
const sage::format::Spec& MaterialFormat() {
    static const sage::format::Spec spec{"sage_material_version", 1, "материал", {}};
    return spec;
}
} // namespace

Material Material::LoadFromFile(const std::string& path) {
    // Через vfs — см. пояснение в SceneSerializer::Load.
    std::string text;
    if (!sage::assets::vfs::ReadText(path, text)) {
        throw std::runtime_error("Не удалось открыть материал: " + path);
    }
    json root;
    try {
        root = json::parse(text);
    } catch (const std::exception& e) {
        throw std::runtime_error("Ошибка парсинга материала (" + path + "): " + e.what());
    }
    {
        std::string err;
        if (!sage::format::Upgrade(root, MaterialFormat(), err)) throw std::runtime_error(err + " (" + path + ")");
    }

    Material m;
    m.Albedo = Vec3FromJson(root.value("albedo", json()), m.Albedo);
    m.Emissive = Vec3FromJson(root.value("emissive", json()), m.Emissive);
    m.Metallic = root.value("metallic", m.Metallic);
    m.Roughness = root.value("roughness", m.Roughness);
    m.Opacity = root.value("opacity", m.Opacity);
    // Свойства рендера читаются ПО ТАБЛИЦЕ. Ключи остались в корне файла, а не
    // уехали во вложенный объект: старые .sagemat обязаны читаться как были, а
    // перекладывание ключей ради красоты структуры — ровно та ломающая правка
    // формата, ради защиты от которой заведены версии сцен.
    for (const MaterialRenderField& f : MaterialRenderFields()) {
        if (!root.contains(f.Key)) continue;
        if (f.Type == MaterialRenderField::Kind::Bool && f.AsBool) {
            m.Render.*f.AsBool = root[f.Key].get<bool>();
        } else if (f.Type == MaterialRenderField::Kind::Enum && f.SetEnum) {
            // Список пишется СЛОВОМ, а не числом: файл материала читают и
            // правят руками, и «cull: front» понятно без таблицы, а «cull: 1»
            // — нет. Неизвестное слово оставляет значение по умолчанию.
            const std::string key = root[f.Key].is_string() ? root[f.Key].get<std::string>() : "";
            for (int i = 0; i < f.EnumCount; ++i) {
                if (key == f.EnumKeys[i]) { f.SetEnum(m.Render, i); break; }
            }
        } else if (f.AsFloat) {
            m.Render.*f.AsFloat = root[f.Key].get<float>();
        }
    }
    // СТАРЫЙ ФЛАЖОК «двусторонний» — в новый список. Материалы, сделанные до
    // появления списка, обязаны выглядеть ровно так же, как выглядели: молча
    // сменить им отсечение значит переделать чужую сцену без спроса.
    if (!root.contains("cull") && root.contains("doubleSided")) {
        m.Render.Cull = root["doubleSided"].get<bool>() ? CullFaces::None : CullFaces::Back;
    }
    m.VertexShaderPath = root.value("vertexShader", m.VertexShaderPath);
    m.FragmentShaderPath = root.value("fragmentShader", m.FragmentShaderPath);
    if (root.contains("params") && root["params"].is_object()) {
        for (auto it = root["params"].begin(); it != root["params"].end(); ++it) {
            const auto& v = it.value();
            if (v.is_number()) {
                m.Params[it.key()] = ShaderParam::Make((float)v.get<double>());
            } else if (v.is_array()) {
                float c[4] = {0, 0, 0, 0};
                size_t n = std::min<size_t>(v.size(), 4);
                for (size_t i = 0; i < n; ++i) c[i] = (float)v[i].get<double>();
                if (n <= 1) m.Params[it.key()] = ShaderParam::Make(c[0]);
                else if (n == 2) m.Params[it.key()] = ShaderParam::Make(glm::vec2(c[0], c[1]));
                else if (n == 3) m.Params[it.key()] = ShaderParam::Make(glm::vec3(c[0], c[1], c[2]));
                else m.Params[it.key()] = ShaderParam::Make(glm::vec4(c[0], c[1], c[2], c[3]));
            }
        }
    }
    if (root.contains("textures") && root["textures"].is_object())
        for (auto it = root["textures"].begin(); it != root["textures"].end(); ++it)
            if (it.value().is_string()) m.TextureParams[it.key()].Path = it.value().get<std::string>();
    m.TexturePath = root.value("texture", m.TexturePath);
    m.NormalMapPath = root.value("normalMap", m.NormalMapPath);
    m.MetallicMapPath = root.value("metallicMap", m.MetallicMapPath);
    m.RoughnessMapPath = root.value("roughnessMap", m.RoughnessMapPath);
    m.AOMapPath = root.value("aoMap", m.AOMapPath);
    m.EmissiveMap = root.value("emissiveMap", m.EmissiveMap);
    m.EmissiveStrength = root.value("emissiveStrength", m.EmissiveStrength);
    m.DiskFingerprint = m.Fingerprint();
    return m;
}

namespace {
// FNV-1a: порядок полей важен, а криптостойкость — нет.
struct Fnv {
    uint64_t H = 1469598103934665603ull;
    void Bytes(const void* p, size_t n) {
        const unsigned char* b = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) {
            H ^= b[i];
            H *= 1099511628211ull;
        }
    }
    void F(float v) { Bytes(&v, sizeof v); }
    void I(int v) { Bytes(&v, sizeof v); }
    void S(const std::string& s) {
        Bytes(s.data(), s.size());
        I((int)s.size());   // граница строки: "ab"+"c" не равно "a"+"bc"
    }
    void V(const glm::vec3& v) { F(v.x); F(v.y); F(v.z); }
};
} // namespace

// Ровно те поля, что пишет SaveToFile, и в том же порядке: отпечаток отвечает
// на вопрос «изменится ли файл», и поле, которого нет в файле, ему чуждо.
uint64_t Material::Fingerprint() const {
    Fnv h;
    h.V(Albedo);
    h.V(Emissive);
    h.F(Metallic);
    h.F(Roughness);
    h.F(Opacity);
    for (const MaterialRenderField& f : MaterialRenderFields()) {
        if (f.Type == MaterialRenderField::Kind::Bool && f.AsBool) h.I(Render.*f.AsBool ? 1 : 0);
        else if (f.Type == MaterialRenderField::Kind::Enum && f.GetEnum) h.I(f.GetEnum(Render));
        else if (f.AsFloat) h.F(Render.*f.AsFloat);
    }
    h.S(VertexShaderPath);
    h.S(FragmentShaderPath);
    // Параметры — в порядке ИМЁН: у unordered_map порядок обхода не задан, и
    // один и тот же набор давал бы разные отпечатки.
    if (!Params.empty()) {
        std::vector<const std::pair<const std::string, ShaderParam>*> sorted;
        sorted.reserve(Params.size());
        for (const auto& kv : Params) sorted.push_back(&kv);
        std::sort(sorted.begin(), sorted.end(),
                  [](const auto* a, const auto* b) { return a->first < b->first; });
        for (const auto* kv : sorted) {
            h.S(kv->first);
            h.I((int)kv->second.Kind);
            h.F(kv->second.Value.x); h.F(kv->second.Value.y);
            h.F(kv->second.Value.z); h.F(kv->second.Value.w);
        }
    }
    if (!TextureParams.empty()) {
        std::vector<std::pair<std::string, std::string>> tex;
        for (const auto& [name, t] : TextureParams) tex.emplace_back(name, t.Path);
        std::sort(tex.begin(), tex.end());
        for (const auto& [name, path] : tex) {
            h.S(name);
            h.S(path);
        }
    }
    h.S(TexturePath);
    h.S(NormalMapPath);
    h.S(MetallicMapPath);
    h.S(RoughnessMapPath);
    h.S(AOMapPath);
    h.S(EmissiveMap);
    h.F(EmissiveStrength);
    return h.H;
}

void Material::SaveToFile(const std::string& path) const {
    json root;
    sage::format::Stamp(root, MaterialFormat());
    root["albedo"] = Vec3ToJson(Albedo);
    root["emissive"] = Vec3ToJson(Emissive);
    root["metallic"] = Metallic;
    root["roughness"] = Roughness;
    root["opacity"] = Opacity;
    for (const MaterialRenderField& f : MaterialRenderFields()) {
        if (f.Type == MaterialRenderField::Kind::Bool && f.AsBool) root[f.Key] = Render.*f.AsBool;
        else if (f.Type == MaterialRenderField::Kind::Enum && f.GetEnum) {
            const int v = std::clamp(f.GetEnum(Render), 0, f.EnumCount - 1);
            root[f.Key] = f.EnumKeys[v];
        } else if (f.AsFloat) root[f.Key] = Render.*f.AsFloat;
    }
    root["vertexShader"] = VertexShaderPath;
    root["fragmentShader"] = FragmentShaderPath;
    for (const auto& [name, prm] : Params) {
        switch (prm.Kind) {
            case ShaderParam::Type::Float: root["params"][name] = prm.Value.x; break;
            case ShaderParam::Type::Vec2:
                root["params"][name] = {prm.Value.x, prm.Value.y}; break;
            case ShaderParam::Type::Vec3:
                root["params"][name] = {prm.Value.x, prm.Value.y, prm.Value.z}; break;
            case ShaderParam::Type::Vec4:
                root["params"][name] = {prm.Value.x, prm.Value.y, prm.Value.z, prm.Value.w}; break;
        }
    }
    for (const auto& [name, t] : TextureParams)
        if (!t.Path.empty()) root["textures"][name] = t.Path;
    root["texture"] = TexturePath;
    root["normalMap"] = NormalMapPath;
    root["metallicMap"] = MetallicMapPath;
    root["roughnessMap"] = RoughnessMapPath;
    root["aoMap"] = AOMapPath;
    root["emissiveMap"] = EmissiveMap;
    root["emissiveStrength"] = EmissiveStrength;

    std::string error;
    if (!sage::WriteFileAtomic(path, root.dump(4) + "\n", error)) {
        throw std::runtime_error("Не удалось сохранить материал: " + error);
    }
    DiskFingerprint = Fingerprint();
}
