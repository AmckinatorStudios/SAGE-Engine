#include "sage/anim/ClipFile.h"
#include "sage/core/FormatVersion.h"
#include "sage/core/AtomicFile.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <unordered_map>

#include <nlohmann/json.hpp>

#include "sage/assets/Pack.h"
#include "sage/core/Log.h"

using json = nlohmann::json;

namespace sage::anim {
namespace {

// Версия формата. Меняется, когда меняется СМЫСЛ полей, а не когда добавляется
// новое: новое поле старый файл просто не содержит, и значение по умолчанию его
// закрывает.
constexpr int kClipVersion = 1;

const char* PathName(AnimPath p) {
    switch (p) {
        case AnimPath::Rotation: return "rotation";
        case AnimPath::Scale:    return "scale";
        default:                 return "translation";
    }
}

AnimPath PathFromName(const std::string& s) {
    if (s == "rotation") return AnimPath::Rotation;
    if (s == "scale") return AnimPath::Scale;
    return AnimPath::Translation;
}

json WriteVectors(const std::vector<glm::vec4>& values, AnimPath target) {
    json result = json::array();
    for (const glm::vec4& v : values) {
        if (target == AnimPath::Rotation) result.push_back(json::array({v.x, v.y, v.z, v.w}));
        else result.push_back(json::array({v.x, v.y, v.z}));
    }
    return result;
}

std::vector<glm::vec4> ReadVectors(const json& field, AnimPath target) {
    if (!field.is_array()) throw std::runtime_error("ожидался массив значений ключей");
    const size_t components = target == AnimPath::Rotation ? 4 : 3;
    std::vector<glm::vec4> result;
    result.reserve(field.size());
    for (const json& value : field) {
        if (!value.is_array() || value.size() < components)
            throw std::runtime_error("некорректное значение ключа");
        glm::vec4 v(0.0f);
        for (size_t i = 0; i < components; ++i) {
            v[i] = value[i].get<float>();
            if (!std::isfinite(v[i])) throw std::runtime_error("неконечное значение ключа");
        }
        result.push_back(v);
    }
    return result;
}

} // namespace

void SaveClip(const ClipAsset& clip, const std::string& path) {
    json root;
    root["sage_anim_version"] = kClipVersion;
    root["name"] = clip.Name;
    root["duration"] = clip.Duration;
    // Только у своего клипа: файл, вынутый из модели, ключа не несёт и
    // остаётся «только для чтения» (см. ClipAsset::Editable).
    if (clip.Editable) root["editable"] = true;

    json channels = json::array();
    for (const ClipAsset::Channel& ch : clip.Channels) {
        json c;
        c["joint"] = ch.Joint;
        c["path"] = PathName(ch.Target);
        c["times"] = ch.Times;
        c["values"] = WriteVectors(ch.Values, ch.Target);
        if (ch.Interp == AnimInterp::Step) c["interp"] = "step";
        if (ch.Interp == AnimInterp::CubicSpline) {
            c["interp"] = "cubic";
            c["inTangents"] = WriteVectors(ch.InTangents, ch.Target);
            c["outTangents"] = WriteVectors(ch.OutTangents, ch.Target);
        }
        channels.push_back(std::move(c));
    }
    root["channels"] = std::move(channels);

    std::string error;
    if (!WriteFileAtomic(path, root.dump(1, '\t'), error))
        throw std::runtime_error("не удалось записать: " + path + ": " + error);
}

ClipAsset LoadClip(const std::string& path) {
    // Через Pack: клипы уезжают в .sagepak вместе с остальными ассетами, и
    // собранная игра читает их оттуда же, откуда читает сцены и материалы.
    std::string text;
    if (!sage::assets::vfs::ReadText(path, text))
        throw std::runtime_error("не удалось прочитать: " + path);

    json root;
    try {
        root = json::parse(text);
    } catch (const std::exception& e) {
        throw std::runtime_error("не разобран как JSON: " + std::string(e.what()));
    }
    {
        static const sage::format::Spec spec{"sage_anim_version", kClipVersion, "клип анимации", {}};
        std::string err;
        if (!sage::format::Upgrade(root, spec, err)) throw std::runtime_error(err);
    }

    ClipAsset clip;
    clip.Name = root.value("name", std::string());
    clip.Duration = root.value("duration", 0.0f);
    if (!std::isfinite(clip.Duration) || clip.Duration < 0.0f)
        throw std::runtime_error("некорректная длительность клипа");
    clip.Editable = root.value("editable", false);
    if (!root.contains("channels") || !root["channels"].is_array()) return clip;

    for (const json& c : root["channels"]) {
        if (!c.is_object()) continue;
        ClipAsset::Channel ch;
        ch.Joint = c.value("joint", std::string());
        ch.Target = PathFromName(c.value("path", std::string("translation")));
        const std::string interp = c.value("interp", std::string("linear"));
        if (interp == "step") ch.Interp = AnimInterp::Step;
        if (interp == "cubic") ch.Interp = AnimInterp::CubicSpline;
        if (!c.contains("times") || !c["times"].is_array() || !c.contains("values") || ch.Joint.empty())
            continue;
        ch.Times = c["times"].get<std::vector<float>>();
        ch.Values = ReadVectors(c["values"], ch.Target);
        if (ch.Times.size() != ch.Values.size() || !std::is_sorted(ch.Times.begin(), ch.Times.end()) ||
            std::any_of(ch.Times.begin(), ch.Times.end(), [](float t) { return !std::isfinite(t) || t < 0.0f; }))
            throw std::runtime_error("некорректные метки времени канала: " + ch.Joint);
        if (ch.Times.empty()) continue;
        if (ch.Interp == AnimInterp::CubicSpline) {
            ch.InTangents = ReadVectors(c.at("inTangents"), ch.Target);
            ch.OutTangents = ReadVectors(c.at("outTangents"), ch.Target);
            if (ch.InTangents.size() != ch.Times.size() || ch.OutTangents.size() != ch.Times.size())
                throw std::runtime_error("некорректные касательные канала: " + ch.Joint);
        }
        clip.Duration = std::max(clip.Duration, ch.Times.back());
        clip.Channels.push_back(std::move(ch));
    }
    return clip;
}

ClipAsset ToAsset(const AnimationClip& clip, const Skeleton& skeleton) {
    ClipAsset out;
    out.Name = clip.Name;
    out.Duration = clip.Duration;
    for (const AnimChannel& ch : clip.Channels) {
        if (ch.Joint < 0 || ch.Joint >= skeleton.Count()) continue;
        ClipAsset::Channel c;
        c.Joint = skeleton.Joints[(size_t)ch.Joint].Name;
        // Кость без имени адресовать нечем: такой канал в файле бесполезен, а
        // при обратной привязке молча пропал бы. Лучше не писать его вовсе.
        if (c.Joint.empty()) continue;
        c.Target = ch.Target;
        c.Interp = ch.Interp;
        c.Times = ch.Times;
        c.Values = ch.Values;
        c.InTangents = ch.InTangents;
        c.OutTangents = ch.OutTangents;
        out.Channels.push_back(std::move(c));
    }
    return out;
}

AnimationClip Bind(const ClipAsset& asset, const Skeleton& skeleton, int* outMissing) {
    std::unordered_map<std::string, int> byName;
    byName.reserve((size_t)skeleton.Count());
    for (int i = 0; i < skeleton.Count(); ++i) {
        const std::string& n = skeleton.Joints[(size_t)i].Name;
        if (!n.empty()) byName.emplace(n, i);
    }

    AnimationClip clip;
    clip.Name = asset.Name;
    clip.Duration = asset.Duration;
    int missing = 0;
    for (const ClipAsset::Channel& c : asset.Channels) {
        auto it = byName.find(c.Joint);
        if (it == byName.end()) { ++missing; continue; }
        AnimChannel ch;
        ch.Joint = it->second;
        ch.Target = c.Target;
        ch.Interp = c.Interp;
        ch.Times = c.Times;
        ch.Values = c.Values;
        ch.InTangents = c.InTangents;
        ch.OutTangents = c.OutTangents;
        clip.Channels.push_back(std::move(ch));
    }
    if (outMissing) *outMissing = missing;
    return clip;
}

std::string ClipFileName(const std::string& modelFileStem, const std::string& clipName) {
    std::string name;
    for (unsigned char ch : clipName) {
        // Разрешаем буквы, цифры, дефис и подчёркивание; кириллицу (>= 0x80)
        // тоже — имена клипов в русских проектах бывают русскими. Всё прочее
        // (пробелы, «|» из 3D-редактора, двоеточия сервисов риггинга) заменяем.
        const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= 'a' && ch <= 'z') || ch == '-' || ch == '_' || ch >= 0x80;
        name.push_back(ok ? (char)ch : '_');
    }
    // Пустое или состоящее из одних заменённых символов имя — не имя.
    if (name.find_first_not_of('_') == std::string::npos) name = "clip";
    return modelFileStem + "." + name + ".sageanim";
}

namespace {
// Обрезка по байтам, но не посреди символа UTF-8 (кириллица в именах клипов).
std::string CleanAndCut(const std::string& in, size_t maxBytes) {
    std::string out;
    for (unsigned char ch : in) {
        const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= 'a' && ch <= 'z') || ch == '-' || ch == '_' || ch >= 0x80;
        out.push_back(ok ? (char)ch : '_');
    }
    if (out.size() > maxBytes) {
        size_t cut = maxBytes;
        while (cut > 0 && ((unsigned char)out[cut] & 0xC0) == 0x80) --cut;
        out.resize(cut);
    }
    if (out.find_first_not_of('_') == std::string::npos) out = "clip";
    return out;
}
} // namespace

std::string ClipImportFileName(const std::string& modelFileStem, const std::string& clipName) {
    // FNV-1a по полным именам: стабилен между запусками и платформами (std::hash — нет).
    uint32_t h = 2166136261u;
    auto mix = [&](const std::string& s) {
        for (unsigned char c : s) { h ^= c; h *= 16777619u; }
        h ^= 0xFFu; h *= 16777619u;   // разделитель: «ab»+«c» != «a»+«bc»
    };
    mix(modelFileStem);
    mix(clipName);
    char hex[16];
    std::snprintf(hex, sizeof hex, "%08x", (unsigned)h);
    return CleanAndCut(modelFileStem, 16) + "." + CleanAndCut(clipName, 24) + "_" + hex + ".sageanim";
}

} // namespace sage::anim
