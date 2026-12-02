#include "AssetSlot.h"
#include "sage/scripting/Languages.h"
#include "Thumbnails.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <unordered_map>

#include "imgui.h"
#include "imgui_internal.h" // BeginDragDropTargetCustom: цель броска на весь слот

#include "AssetPreview.h"
#include "CreateAssetDialog.h"
#include "EditorHost.h"
#include "EditorIcons.h"
#include "Localization.h"
#include "Project.h"

#include "sage/assets/import/Importer.h"
#include "sage/render/Material.h"
#include "sage/render/Mesh.h"
#include "sage/render/ModelLoader.h"
#include "sage/render/ResourceManager.h"

namespace fs = std::filesystem;

namespace assetslot {

std::filesystem::path ProjectRoot(EditorHost& host) { return host.CurrentProject().AssetsDir(); }


namespace {

std::string Lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// Запись кэша обложек. Кэш общий на весь редактор (слоты, панель ассетов,
// файловый диалог): снять обложку — это полный проход сцены со светом, а
// рисуются они каждый кадр.
struct Cached {
    uint64_t Id = 0;
    long long Stamp = 0; // время правки файла: правка материала обязана обновить обложку
    int LastFrame = 0;
    // Правка БЕЗ сохранения файла: отпечаток материала разошёлся с тем, с
    // которого снята обложка (см. Material::Fingerprint).
    std::weak_ptr<Material> Mat;
    uint64_t Print = 0;
    int Pixels = 0;
};

bool Fresh(const Cached& c) {
    const std::shared_ptr<Material> mat = c.Mat.lock();
    return !mat || mat->Fingerprint() == c.Print;
}

std::unordered_map<std::string, Cached>& Cache() {
    static std::unordered_map<std::string, Cached> cache;
    return cache;
}

} // namespace

uint64_t Cover(AssetPreview* preview, const fs::path& path, int size, bool* pending) {
    if (pending) *pending = false;
    if (path.empty()) return 0;
    const std::string key = path.string();
    const std::string ext = Lower(path.extension().string());

    // Картинки не рендерятся — они уже картинки. Берутся из кэша ОБЛОЖЕК
    // (Thumbnails.h): уменьшенные, фоном. Через GetTexture картинка 4096²
    // декодировалась в кадре целиком ради квадратика в инспекторе.
    if (KindOf(path) == Kind::Texture) {
        const thumbs::Thumb t = thumbs::Get(path, thumbs::Size::Tile);
        if (pending) *pending = t.Loading;
        return t.Id;
    }
    if (!preview) return 0;

    const bool renderable = ext == ".sagemat" || ext == ".sageprefab" || ext == ".sagemesh" ||
                            ModelLoader::IsSupportedModel(key);
    if (!renderable) return 0;

    std::error_code ec;
    const auto write = fs::last_write_time(path, ec);
    const long long stamp = ec ? 0 : (long long)write.time_since_epoch().count();

    // Раздельные снимки для разных размеров: крупное превью может появиться
    // в том же кадре, в котором мелкий снимок уже передали ImGui.
    constexpr int kSizeStep = 32;
    const int pixels = std::clamp(size, kSizeStep, 1024);
    size = ((pixels + kSizeStep - 1) / kSizeStep) * kSizeStep;
    const std::string cacheKey = key + "@" + std::to_string(size);
    auto& cache = Cache();
    const int frame = ImGui::GetFrameCount();
    auto it = cache.find(cacheKey);
    if (it != cache.end()) {
        it->second.LastFrame = frame;
        if (it->second.Stamp == stamp && Fresh(it->second)) return it->second.Id;
    }

    static int lastRenderFrame = -1;
    if (lastRenderFrame == frame) {
        // Очередь занята этим кадром — отдаём прошлую обложку, если была.
        if (pending) *pending = true;
        return it != cache.end() ? it->second.Id : 0;
    }

    const std::string bufferKey = "slot:" + cacheKey;
    uint64_t id = 0;
    // См. AssetsPanel::CoverFor: снимок с картами «в пути» не запоминается.
    bool provisional = false;
    std::shared_ptr<Material> shot;
    if (ext == ".sagemat") {
        shot = ResourceManager::Instance().GetMaterial(key);
        if (shot) id = preview->RenderMaterial(shot, size, bufferKey);
        provisional = ResourceManager::Instance().PendingAsyncTextures() > 0;
    } else if (ext == ".sageprefab") {
        id = preview->RenderPrefab(key, size, bufferKey);
        provisional = ResourceManager::Instance().PendingAsyncTextures() > 0;
    } else {
        // Модель — фоном (AssetPreview::RenderModelCover): пока идёт разбор,
        // слот показывает прошлую обложку или значок.
        bool parsing = false;
        id = preview->RenderModelCover(key, size, bufferKey, parsing);
        if (parsing) {
            if (pending) *pending = true;
            return it != cache.end() ? it->second.Id : 0;
        }
    }
    lastRenderFrame = frame;
    cache[cacheKey] = Cached{id, provisional ? -1 : stamp, frame, shot,
                             shot ? shot->Fingerprint() : 0, size};

    // Обложки, на которые давно никто не смотрел, отпускаем вместе с их
    // буферами: слот, которому за сеанс назначили десяток разных материалов,
    // иначе держал бы в видеопамяти их все.
    constexpr int kLargeCoverLimit = 8;
    int largeCovers = 0;
    auto oldestLarge = cache.end();
    for (auto it2 = cache.begin(); it2 != cache.end();) {
        if (frame - it2->second.LastFrame > 240) {
            preview->ReleaseTarget("slot:" + it2->first);
            it2 = cache.erase(it2);
        } else {
            const Cached& cover = it2->second;
            if (cover.Pixels > 192 && cover.Id) {
                ++largeCovers;
                if (cover.LastFrame != frame && (oldestLarge == cache.end() ||
                    cover.LastFrame < oldestLarge->second.LastFrame)) {
                    oldestLarge = it2;
                }
            }
            ++it2;
        }
    }
    if (largeCovers > kLargeCoverLimit && oldestLarge != cache.end()) {
        preview->ReleaseTarget("slot:" + oldestLarge->first);
        cache.erase(oldestLarge);
    }
    return id;
}

Kind KindOf(const fs::path& path) {
    // Папка узнаётся не по расширению, а по диску: у каталога расширения нет,
    // и «assets/sky» ничем не отличается от файла без расширения. Спрашивать
    // приходится файловую систему — зато один раз и в одном месте.
    std::error_code ec;
    if (!path.empty() && fs::is_directory(path, ec)) return Kind::Folder;

    const std::string ext = Lower(path.extension().string());
    if (ext == ".sagemat") return Kind::Material;
    if (ext == ".sageprefab") return Kind::Prefab;
    if (ext == ".sage") return Kind::Scene;
    if (sage::scripting::IsScriptPath(path.string())) return Kind::Script;
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp" ||
        ext == ".hdr" || ext == ".sagetex")
        return Kind::Texture;
    if (ext == ".wav" || ext == ".ogg" || ext == ".mp3") return Kind::Audio;
    // Оба расширения — «клип»: .sageanim вынут из модели (кости), .sageclip
    // свой (свойства объектов). Для слота это одно и то же: и тот и другой
    // кладут в поле «клип», и разбираться, который из них, — дело того, кто
    // его проигрывает, а не того, кто его выбирает.
    if (ext == ".sageanim" || ext == ".sageclip") return Kind::Animation;
    if (ext == ".vert" || ext == ".frag" || ext == ".glsl") return Kind::Shader;
    if (ext == ".ttf" || ext == ".otf") return Kind::Font;
    if (ext == ".sagefx") return Kind::Effect;
    if (ext == ".sageuistyle") return Kind::UiStyle;
    if (ext == ".sageui") return Kind::Interface;
    if (ext == ".aigraph") return Kind::AiGraph;
    if (ext == ".sageanimgraph") return Kind::AnimGraph;
    if (ext == ".sgraph" || ext == ".vgraph") return Kind::VisualScript;   // .vgraph — старые файлы
    // Модели спрашиваются у РЕЕСТРА импортёров, а не у списка здесь: движок
    // умеет .obj/.gltf/.glb/.fbx/.blend/.bbmodel и пополняется плагинами.
    if (ext == ".sagemesh" || ModelLoader::IsSupportedModel(path.string())) return Kind::Model;
    return Kind::Any;
}

bool Accepts(Kind slot, const fs::path& path) {
    if (slot == Kind::Any) return true;
    return KindOf(path) == slot;
}

const char* KindName(Kind kind) {
    switch (kind) {
        case Kind::Model:    return T("model");
        case Kind::Material: return T("material");
        case Kind::Texture:  return T("texture");
        case Kind::Script:   return T("script");
        case Kind::Prefab:   return T("prefab");
        case Kind::Scene:    return T("scene");
        case Kind::Audio:    return T("sound");
        case Kind::Animation: return T("animation clip");
        case Kind::Shader:   return T("shader");
        case Kind::Folder:   return T("folder");
        case Kind::Font:     return T("font");
        case Kind::Effect:   return T("particle effect");
        case Kind::UiStyle:  return T("interface style");
        case Kind::Interface: return T("interface");
        case Kind::AiGraph:  return T("AI graph");
        case Kind::AnimGraph: return T("animation graph");
        case Kind::VisualScript: return T("script graph");
        default:             return T("file");
    }
}

const char* KindIcon(Kind kind) {
    switch (kind) {
        case Kind::Model:    return "model";
        case Kind::Material: return "material";
        case Kind::Texture:  return "texture";
        case Kind::Script:   return "script";
        case Kind::Prefab:   return "prefab";
        case Kind::Scene:    return "scene";
        case Kind::Audio:    return "audio";
        case Kind::Animation: return "anim";
        case Kind::Shader:   return "shader";
        case Kind::Folder:   return "folder";
        case Kind::Font:     return "file";
        case Kind::Effect:   return "particles";
        case Kind::UiStyle:  return "ui-panel";
        case Kind::Interface: return "layout";
        case Kind::AiGraph:  return "wire";
        case Kind::AnimGraph: return "anim";
        case Kind::VisualScript: return "wire";
        default:             return "file";
    }
}

std::vector<std::string> Extensions(Kind kind) {
    switch (kind) {
        case Kind::Model:    return sage::assets::ImporterRegistry::Instance().Extensions();
        case Kind::Material: return {".sagemat"};
        case Kind::Texture:  return {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".hdr", ".sagetex"};
        case Kind::Script:   return sage::scripting::ScriptExtensions();
        case Kind::Prefab:   return {".sageprefab"};
        case Kind::Scene:    return {".sage"};
        case Kind::Audio:    return {".wav", ".ogg", ".mp3"};
        case Kind::Animation: return {".sageanim", ".sageclip"};
        case Kind::Shader:   return {".vert", ".frag", ".glsl"};
        case Kind::Font:     return {".ttf", ".otf"};
        case Kind::Effect:   return {".sagefx"};
        case Kind::UiStyle:  return {".sageuistyle"};
        case Kind::Interface: return {".sageui"};
        case Kind::AiGraph:  return {".aigraph"};
        case Kind::AnimGraph: return {".sageanimgraph"};
        case Kind::VisualScript: return {".sgraph", ".vgraph"};
        // У папки расширений нет: диалог выбирает КАТАЛОГ, а подсказка «поддер-
        // живаются…» в отказе остаётся пустой — перечислять там нечего.
        case Kind::Folder:   return {};
        default:             return {};
    }
}

void BeginDrag(const fs::path& path, AssetPreview* preview) {
    const std::string p = path.string();
    ImGui::SetDragDropPayload(kPayload, p.c_str(), p.size() + 1);
    const uint64_t thumb = Cover(preview, path, 64);
    if (thumb) {
        ImGui::Image((ImTextureID)(std::intptr_t)thumb, ImVec2(48, 48), ImVec2(0, 1), ImVec2(1, 0));
        ImGui::SameLine();
    } else {
        EditorIcons::Inline(KindIcon(KindOf(path)));
        ImGui::SameLine(0.0f, 0.0f);
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(path.filename().string().c_str());
}

bool CanCreate(Kind kind) {
    return kind == Kind::Material || kind == Kind::Script || kind == Kind::Scene || kind == Kind::VisualScript ||
           kind == Kind::AiGraph || kind == Kind::AnimGraph;
}

namespace {
// Создано окном «Создать…» по просьбе слота: путь ждёт, пока слот нарисуется
// снова, и отдаётся ему как назначение. Ключ — идентификатор слота в ImGui:
// окно закрывается в другом месте кадра, и вернуть результат напрямую некуда.
std::unordered_map<ImGuiID, std::string>& CreatedForSlot() {
    static std::unordered_map<ImGuiID, std::string> m;
    return m;
}

// Какие виды логики (LogicKinds.h) предлагает «+» этого слота.
const char* LogicSlot(Kind kind) {
    switch (kind) {
        case Kind::Script: return "script";
        case Kind::VisualScript: return "visual";
        case Kind::AiGraph: return "ai";
        default: return "";
    }
}

sage::editor::createasset::What CreateWhat(Kind kind) {
    using W = sage::editor::createasset::What;
    switch (kind) {
        case Kind::Material: return W::Material;
        case Kind::Scene: return W::Scene;
        case Kind::AnimGraph: return W::AnimGraph;
        default: return W::Script;
    }
}
} // namespace

namespace {
bool s_compact = false;
} // namespace

void SetCompact(bool on) { s_compact = on; }
bool Compact() { return s_compact; }

Result Draw(EditorHost& host, const char* id, Kind kind, const std::string& path,
            AssetPreview* preview, const char* emptyHint, const Actions* actions) {
    Result result;
    ImGui::PushID(id);
    const ImGuiID slotKey = ImGui::GetID("##slot_key");
    {
        auto& created = CreatedForSlot();
        auto it = created.find(slotKey);
        if (it != created.end()) {
            result.Changed = true;
            result.Path = host.CurrentProject().AssetRef(it->second);
            created.erase(it);
        }
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const float thumb = s_compact ? ImGui::GetFrameHeight() + 6.0f : 56.0f;
    const float height = thumb + 8.0f;
    const float width = std::max(180.0f, ImGui::GetContentRegionAvail().x);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + width, p0.y + height);

    // Место в раскладке занимается СРАЗУ, до содержимого: дальше всё рисуется
    // абсолютными координатами поверх, и без резерва следующий виджет лёг бы на
    // слот. Кнопки подаются позже фона и поэтому получают наведение первыми.
    ImGui::Dummy(ImVec2(width, height));
    // ИДЕНТИФИКАТОР БЕРЁТСЯ У СТЕКА, А НЕ У Dummy. Dummy добавляет элемент с
    // НУЛЕВЫМ id, поэтому GetItemID() отдавал ноль у КАЖДОГО слота, а
    // BeginDragDropTargetCustom нулевой id запрещает прямо (IM_ASSERT(id != 0)):
    // в отладочной сборке это падение, в обычной — общая цель приёма на все
    // слоты сразу, и стоит им перекрыться, как бросок уезжает не в тот слот.
    // GetID даёт свой id каждому слоту: в стеке уже лежит его имя.
    const ImGuiID slotId = ImGui::GetID("##slotdrop");

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(ImVec4(1, 1, 1, 0.045f)), 6.0f);

    // --- Приём броска на ВЕСЬ слот -----------------------------------------
    //
    // Цель по всей карточке, а не по одному полю ввода: попасть мышью в узкую
    // строку, таща файл, неудобно, а промах выглядит как отказ. И ответ даётся
    // ДО отпускания кнопки (AcceptBeforeDelivery): рамка зелёная — возьму,
    // красная с подсказкой — не тот тип. Молчащий слот неотличим от сломанного.
    bool hoveringPayload = false;
    bool payloadOk = false;
    std::string payloadPath;
    if (ImGui::BeginDragDropTargetCustom(ImRect(p0, p1), slotId)) {
        const ImGuiDragDropFlags flags =
            ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayload, flags)) {
            payloadPath.assign((const char*)p->Data, (size_t)p->DataSize);
            if (!payloadPath.empty() && payloadPath.back() == '\0') payloadPath.pop_back();
            hoveringPayload = true;
            payloadOk = Accepts(kind, payloadPath);
            if (payloadOk && p->IsDelivery()) {
                result.Changed = true;
                result.Path = host.CurrentProject().AssetRef(payloadPath);
            }
        }
        ImGui::EndDragDropTarget();
    }
    if (hoveringPayload) {
        const ImU32 col = payloadOk ? IM_COL32(120, 210, 130, 255) : IM_COL32(230, 110, 110, 255);
        dl->AddRect(p0, p1, col, 6.0f, 0, 2.0f);
        if (!payloadOk) {
            ImGui::BeginTooltip();
            ImGui::Text(T("Needs a %s"), KindName(kind));
            const std::vector<std::string> exts = Extensions(kind);
            std::string list;
            for (const std::string& e : exts) {
                if (!list.empty()) list += ", ";
                list += e;
            }
            if (!list.empty()) ImGui::TextDisabled("%s", list.c_str());
            ImGui::EndTooltip();
        }
    }

    // --- Обложка ------------------------------------------------------------
    //
    // Ссылка хранится ОТНОСИТЕЛЬНОЙ (см. Project::AssetRef), а текущая папка
    // процесса — не обязательно корень проекта. Поэтому всё, что смотрит на
    // диск (тип, обложка, «файла нет»), работает с РАЗРЕШЁННЫМ путём: иначе
    // слот папки не узнал бы в своей ссылке каталог и подписывал бы её «файл».
    std::error_code resolveEc;
    fs::path assetPath = path;
    if (!path.empty() && !fs::exists(assetPath, resolveEc))
        assetPath = host.CurrentProject().Dir() / path;
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 4.0f, p0.y + 4.0f));
    ImGui::InvisibleButton("##thumb", ImVec2(thumb, thumb));
    const bool thumbHovered = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked() && !path.empty()) {
        // Щелчок по обложке показывает файл в панели Assets. Это ответ на
        // вопрос «а где он лежит?», который иначе решался поиском по дереву
        // проекта с именем из этого же слота в голове.
        host.ShowAssetInPanel(path);
    }
    const ImVec2 t0(p0.x + 4.0f, p0.y + 4.0f);
    const ImVec2 t1(t0.x + thumb, t0.y + thumb);
    dl->AddRectFilled(t0, t1, ImGui::GetColorU32(ImVec4(0, 0, 0, 0.28f)), 5.0f);

    const uint64_t tex = Cover(preview, assetPath, (int)thumb);
    // Шахматка под картинкой: без неё прозрачные места сливаются с фоном слота,
    // и текстура с альфой выглядит просто дырявой.
    if (tex && KindOf(assetPath) == Kind::Texture) {
        const float checker = 8.0f;
        dl->PushClipRect(t0, t1, true);
        for (float y = t0.y; y < t1.y; y += checker) {
            for (float x = t0.x; x < t1.x; x += checker) {
                const bool odd = ((int)((x - t0.x) / checker) + (int)((y - t0.y) / checker)) % 2;
                dl->AddRectFilled(ImVec2(x, y), ImVec2(x + checker, y + checker),
                                  odd ? IM_COL32(68, 68, 74, 255) : IM_COL32(50, 50, 56, 255));
            }
        }
        dl->PopClipRect();
    }
    if (tex) {
        dl->AddImageRounded((ImTextureID)(std::intptr_t)tex, t0, t1, ImVec2(0, 1), ImVec2(1, 0),
                            IM_COL32_WHITE, 5.0f);
    } else {
        const float glyph = 28.0f;
        EditorIcons::Overlay(t0.x + (thumb - glyph) * 0.5f, t0.y + (thumb - glyph) * 0.5f, glyph,
                             KindIcon(kind),
                             path.empty() ? glm::vec3(0.45f, 0.46f, 0.5f)
                                          : glm::vec3(0.72f, 0.74f, 0.78f));
    }
    if (thumbHovered && !path.empty()) {
        dl->AddRect(t0, t1, ImGui::GetColorU32(ImGuiCol_NavHighlight), 5.0f, 0, 1.5f);
        ImGui::SetTooltip("%s\n%s", path.c_str(), T("Click — show in Assets"));
    }

    // Слот — ИСТОЧНИК перетаскивания: назначенный ассет можно перетащить в
    // другой слот, не разыскивая его файл в дереве проекта.
    if (!path.empty() && ImGui::BeginDragDropSource(ImGuiDragDropFlags_None)) {
        BeginDrag(assetPath, preview);
        ImGui::EndDragDropSource();
    }

    // --- Имя и кнопки -------------------------------------------------------
    const float rightEdge = p1.x - 6.0f;
    const float btnStripW = ImGui::GetFrameHeight() * 2.0f + style.ItemSpacing.x + 8.0f;
    ImGui::SetCursorScreenPos(ImVec2(t1.x + 8.0f, s_compact ? p0.y + (height - ImGui::GetTextLineHeight()) * 0.5f : p0.y + 5.0f));
    ImGui::BeginGroup();
    // Текст переносится по границе кнопок, а не уезжает под них: подпись длиной
    // с путь иначе оказывалась наполовину под «Обзор…» и читалась как обрывок.
    ImGui::PushTextWrapPos(rightEdge - btnStripW);
    if (path.empty() && s_compact) {
        // Одной строкой — «перетащите сюда» без второй строки.
        ImGui::TextDisabled("%s", T("Drag an asset here"));
        if (emptyHint && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", emptyHint);
    } else if (path.empty()) {
        ImGui::TextDisabled("%s", emptyHint ? emptyHint : T("Not assigned"));
        ImGui::TextDisabled("%s", T("Drag an asset here"));
    } else if (s_compact) {
        std::error_code ec;
        const bool missing = !fs::exists(assetPath, ec);
        if (missing) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", assetPath.filename().string().c_str());
        else ImGui::TextUnformatted(assetPath.filename().string().c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", missing ? T("File not found") : path.c_str());
    } else {
        const std::string name = assetPath.filename().string();
        ImGui::TextUnformatted(name.c_str());
        // Файла нет — это самая частая причина «объект стал белым/пропал», и
        // узнать о ней надо в слоте, а не по виду сцены.
        // Ссылка в компоненте относительная (см. Project::AssetRef), а
        // текущая папка процесса — не обязательно корень проекта, поэтому
        // ищем в обоих местах.
        std::error_code ec;
        const bool missing = !fs::exists(assetPath, ec);
        if (missing) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", T("File not found"));
        } else {
            ImGui::TextDisabled("%s", KindName(KindOf(assetPath)));
        }
    }
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();

    // Кнопки прижаты к правому краю слота: их место не должно зависеть от длины
    // имени файла, иначе «убрать» каждый раз оказывается в новом месте.
    const float btnH = ImGui::GetFrameHeight();
    // Третья кнопка — действие слота: «+» у пустого, «править» у заполненного.
    const bool canCreate = path.empty() && (CanCreate(kind) || (actions && actions->Create));
    const bool canEdit = !path.empty() && ((actions && actions->Edit) || kind == Kind::Script || kind == Kind::Shader);
    const int buttons = (canCreate || canEdit) ? 3 : 2;
    ImGui::SetCursorScreenPos(ImVec2(rightEdge - btnH * (float)buttons - style.ItemSpacing.x * (float)(buttons - 1),
                                     s_compact ? p0.y + (height - btnH) * 0.5f : p0.y + height - btnH - 5.0f));
    if (canCreate) {
        char tip[96];
        std::snprintf(tip, sizeof(tip), T("Create a new %s here"), KindName(kind));
        if (EditorIcons::IconOnlyButton("plus", tip)) {
            if (actions && actions->Create) {
                actions->Create();
            } else {
                sage::editor::createasset::Request req;
                req.Kind = CreateWhat(kind);
                req.Slot = LogicSlot(kind);
                req.Name = actions && !actions->SuggestedName.empty() ? actions->SuggestedName
                           : kind == Kind::Material ? "NewMaterial"
                           : kind == Kind::Scene    ? "NewScene"
                           : kind == Kind::AnimGraph ? "NewAnimGraph"
                                                    : "NewScript";
                req.Done = [slotKey](const fs::path& made) { CreatedForSlot()[slotKey] = made.string(); };
                sage::editor::createasset::Open(req);
            }
        }
        ImGui::SameLine();
    } else if (canEdit) {
        const bool active = actions && actions->EditActive;
        const char* tip = actions && actions->Edit ? (active ? T("Hide the settings") : T("Edit here"))
                                                   : T("Open in the code editor");
        if (EditorIcons::IconOnlyButton("pencil", tip, active)) {
            if (actions && actions->Edit) {
                actions->Edit();
            } else {
                fs::path file = path;
                std::error_code ec;
                if (file.is_relative() && host.CurrentProject().Loaded() &&
                    fs::exists(host.CurrentProject().Dir() / file, ec))
                    file = host.CurrentProject().Dir() / file;
                host.OpenFileInSystemEditor(file);
            }
        }
        ImGui::SameLine();
    }
    if (EditorIcons::IconOnlyButton("folder", T("Browse..."))) result.BrowseRequested = true;
    ImGui::SameLine();
    ImGui::BeginDisabled(path.empty());
    if (EditorIcons::IconOnlyButton("trash", T("Remove"))) {
        result.Changed = true;
        result.Cleared = true;
        result.Path.clear();
    }
    ImGui::EndDisabled();

    // Курсор — под карточку, и ОБЯЗАТЕЛЬНО пустым элементом после него: голый
    // SetCursorScreenPos в конце виджета раздвигает границы родителя, не подав
    // ни одного элемента, и в ячейке таблицы или дочернем окне ImGui на это
    // ругается каждый кадр. Dummy нулевой высоты даёт тот же отступ снизу
    // (ItemSpacing) и честно отмечает, где виджет кончился.
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::PopID();
    return result;
}

} // namespace assetslot
