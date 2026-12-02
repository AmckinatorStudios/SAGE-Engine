#include <cstdarg>
#include "InspectorControls.h"
#include "InspectorPanel.h"
#include "../EditorTheme.h"
#include "sage/render/ParticleEffectIO.h"
#include "sage/core/Paths.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <system_error>
#include <memory>
#include <string>
#include <vector>

#include "imgui.h"

#include "EditorHost.h"
#include "sage/core/Log.h"
#include <algorithm>

#include "AssetSlot.h"
#include "EditorIcons.h"
#include "ModelMaterialImport.h"
#include "Project.h"
#include "sage/render/ResourceManager.h"
#include "sage/assets/import/Importer.h"
#include "sage/render/ModelLoader.h"
#include "sage/render/ModelMaterial.h"
#include "sage/assets/AssetDatabase.h"
#include "sage/render/SkinnedModel.h"
#include "sage/scene/Components.h"
#include "sage/ui/UI.h"
#include "sage/ui/UIIcons.h"
#include "sage/ui/UIPresets.h"
#include "../Localization.h"

namespace ictl = sage::editor::ictl;

namespace fs = std::filesystem;

void InspectorPanel::Draw(EditorHost& host, bool* open, const std::string& windowId) {
    // Обложки в файловом диалоге рисуются ТЕМ ЖЕ превью, что и слоты этой
    // панели: второй набор буферов в видеопамяти ради модального окна не нужен.
    m_browser.SetPreview(&m_preview);
    // Результат обзора приходит через кадр после нажатия — кладём его туда, ради
    // чего диалог открывали. Draw() зовётся РОВНО ОДИН РАЗ за кадр: у модалки
    // ImGui одно состояние на всю панель, и второй вызов открывал бы её поверх
    // себя же.
    if (m_browser.Draw()) {
        // AssetRef, а не Result().string(): диалог отдаёт АБСОЛЮТНЫЙ путь, и в
        // таком виде он до сих пор уезжал в сцену — работая в этом редакторе на
        // этой машине и нигде больше (см. Project::AssetRef).
        const std::string picked = host.CurrentProject().AssetRef(m_browser.Result());

        if (m_browseScriptEntity >= 0) {
            // Скрипт адресован СУЩНОСТИ, а не полю: за кадр ожидания сцену могли
            // перезагрузить, и указатель на поле компонента уже никуда не годился бы.
            GameObject target = host.CurrentScene().Get(m_browseScriptEntity);
            const int slot = m_browseScriptSlot;
            m_browseScriptEntity = -1;
            m_browseScriptSlot = -1;
            if (target.Valid()) {
                host.PushUndoSnapshot();
                // Файл меняется у ОДНОГО скрипта: раньше компонент заменялся
                // целиком, и вместе с ним пропадали значения переменных (а теперь
                // пропадали бы и соседние скрипты).
                ScriptComponent& sc = host.CurrentScene().Registry().get_or_emplace<ScriptComponent>(target.Entity());
                if (slot >= 0 && slot < (int)sc.Scripts.size()) sc.Scripts[(size_t)slot].Path = picked;
                else sc.Add(picked);
            }
        } else if (m_browseAudioEntity >= 0) {
            // Звук адресован сущности — ровно как скрипт выше.
            GameObject target = host.CurrentScene().Get(m_browseAudioEntity);
            m_browseAudioEntity = -1;
            if (target.Valid()) {
                host.PushUndoSnapshot();
                entt::registry& reg = host.CurrentScene().Registry();
                AudioSourceComponent& au = reg.get_or_emplace<AudioSourceComponent>(target.Entity());
                au.Clip = picked;
            }
        } else if (m_browseLoadEffectEntity >= 0 || m_browseSaveEffectEntity >= 0) {
            // Эффект частиц адресован сущности — как скрипт и звук выше.
            const bool save = m_browseSaveEffectEntity >= 0;
            GameObject target = host.CurrentScene().Get(save ? m_browseSaveEffectEntity : m_browseLoadEffectEntity);
            m_browseLoadEffectEntity = m_browseSaveEffectEntity = -1;
            ParticleEmitterComponent* pe =
                target.Valid() ? target.Registry()->try_get<ParticleEmitterComponent>(target.Entity()) : nullptr;
            if (pe) {
                std::string err;
                const std::string file = sage::PathToUtf8(m_browser.Result());
                if (save) {
                    if (!sage::fx::SaveEffectFile(file, pe->Effect, &err))
                        LOG_ERROR("Editor") << "Эффект не сохранился: " << err;
                } else {
                    sage::fx::ParticleEffect loaded;
                    if (sage::fx::LoadEffectFile(file, loaded, &err)) {
                        host.PushUndoSnapshot();
                        pe->Effect = loaded;
                        pe->RestartRequested = true;
                    } else {
                        LOG_ERROR("Editor") << "Эффект не загрузился: " << err;
                    }
                }
            }
        } else if (m_browseTarget) {
            if (m_browseIsMesh) {
                m_browseIsMesh = false;
                // Keep the old reference until SetEntityMesh compares it with
                // the chosen model. Writing the path first bypassed its slot
                // reset and painted the new model with the old model's parts.
                if (GameObject sel = host.InspectedObject();
                    sel.Valid() && sel.Registry()->all_of<MeshRendererComponent>(sel.Entity()) &&
                    &sel.Renderer().Ref.path == m_browseTarget) {
                    host.PushUndoSnapshot();
                    SetEntityMesh(host.CurrentProject(), *sel.Registry(), sel.Entity(),
                                  MeshRef::Type::Model, picked, nullptr);
                    m_pendingMeshLoad = true;
                }
            } else {
                *m_browseTarget = picked;
            }
            m_browseTarget = nullptr;
            if (m_browseIsMaterial && m_browseCreateMaterial) {
                // Путь спросили ради СОЗДАНИЯ: файла ещё нет, его надо записать.
                m_browseIsMaterial = false;
                m_browseCreateMaterial = false;
                // Проверка на компонент: пока диалог был открыт, выделение
                // могло уйти на пустой объект — у него меша нет вовсе.
                if (GameObject sel = host.InspectedObject();
                    sel.Valid() && sel.Registry()->all_of<MeshRendererComponent>(sel.Entity())) {
                    WriteMaterialForObject(host, sel.Renderer(), m_browser.Result().string());
                }
            } else if (m_browseIsMaterial) {
                m_browseIsMaterial = false;
                // Материал грузим сразу: без указателя объект остался бы с путём
                // и без вида — «выбрал материал, ничего не произошло».
                if (GameObject sel = host.InspectedObject();
                    sel.Valid() && sel.Registry()->all_of<MeshRendererComponent>(sel.Entity())) {
                    MeshRendererComponent& mr = sel.Renderer();
                    if (!mr.MaterialPath.empty())
                        mr.MaterialPtr = ResourceManager::Instance().GetMaterial(mr.MaterialPath);
                    // Выбирали могли и для слота части модели. Какой именно это
                    // был слот, здесь уже не известно — путь ушёл прямо в поле, —
                    // а перечитать их все стоит одного обращения к кэшу на слот.
                    for (MaterialSlot& slot : mr.Slots) {
                        slot.Ptr = slot.Path.empty()
                                       ? nullptr
                                       : ResourceManager::Instance().GetMaterial(slot.Path);
                    }
                }
            }
            if (m_browseIsShader) {
                if (std::shared_ptr<Material> m =
                        ResourceManager::Instance().GetMaterial(host.InspectedAssetPath().string())) {
                    m->ShaderPtr.reset();
                }
            }
        }
    }

    ImGui::Begin(EditorIcons::WindowTitle("inspector", T("Inspector"), windowId.c_str()).c_str(), open);
    // Инструмент пространства (узел графа анимации) занимает инспектор своим
    // выделенным элементом; выбор объекта возвращает обычные свойства.
    if (host.DrawToolInspector()) {
        ImGui::End();
        return;
    }

    // --- ЗАМОК --------------------------------------------------------------
    //
    // Пока он заперт, панель показывает то же, что и в момент запирания, — и
    // это единственный способ перетащить сюда текстуру из Assets: чтобы начать
    // перетаскивание, по файлу надо нажать, а нажатие меняет выбранный ассет и
    // уводит панель на него же. Слота, в который тащили, к моменту отпускания
    // кнопки просто не остаётся.
    // ЗАМОК СТОИТ У ПРАВОГО КРАЯ ЗАГОЛОВКА, а не отдельной строкой.
    //
    // Под него была отдана целая строка панели — кнопка, подпись «Заперто» и
    // черта под ними, — при том что нажимают его редко и по конкретному поводу
    // (перетащить файл из Assets в слот). Постоянная строка ради редкого
    // действия съедала место у того, ради чего панель и открыта: у полей.
    // Теперь он в одном ряду с именем предмета правки и занимает ровно свою
    // ширину; запертое состояние видно по подсветке самой кнопки.
    const bool locked = host.InspectorLocked();

    // ------------------------------------------------------------------------
    // ОДИН ПРЕДМЕТ ПРАВКИ ЗА РАЗ — ТОТ, ЧТО ВЫБРАН ПОСЛЕДНИМ.
    //
    // Здесь были две вкладки, «Объект» и «Ассет»: панель показывала сущность
    // сцены и файл из Assets как два разных предмета правки. Мысль верная —
    // это и правда разные вещи, — а вот вкладки её не выражали: они
    // показывали, что выбрано ДВА предмета сразу, при том что правят всегда
    // один, и переключались сами, стоило щёлкнуть по чему угодно. Строка
    // вкладок при этом стояла всегда и отнимала место у полей.
    //
    // Теперь панель показывает ФОКУС: щёлкнули по объекту — объект, щёлкнули
    // по файлу в Assets — файл. Вернуться ко второму — это щелчок по нему же,
    // то есть ровно тот жест, которым его и выбирают. Чем именно правят
    // сейчас, видно по заголовку раздела (см. DrawSectionHeader).
    // ------------------------------------------------------------------------
    const AssetKind assetKind = ClassifyAsset(host.InspectedAssetPath());
    const bool hasEntity = host.InspectedObject().Valid();
    const bool hasAsset = assetKind != AssetKind::None;

    // Что выбрали последним. Сравниваем с прошлым кадром: событий выбора панель
    // не получает, а сравнение состояния даёт ровно тот же ответ.
    const int entityId = hasEntity ? host.InspectedObject().Id() : -1;
    const std::string assetPath = host.InspectedAssetPath().string();
    // Под замком фокус не переключается: замок для того и нужен, чтобы панель
    // держала свой предмет, пока в Assets выбирают файл под перетаскивание.
    if (!locked) {
        if (entityId != m_lastEntityId && hasEntity) m_focus = Focus::Object;
        if (assetPath != m_lastAssetPath && hasAsset) m_focus = Focus::Asset;
    }
    m_lastEntityId = entityId;
    m_lastAssetPath = assetPath;

    if (!hasEntity && !hasAsset) {
        ImGui::TextDisabled("%s", T("Nothing selected"));
        DrawLockButton(host);   // и здесь: запереть панель можно и с пустым выбором
        ImGui::Spacing();
        // TextWrapped, а не две строки текста: панель узкая и её ширину меняют,
        // а обрезанная посередине подсказка бесполезнее отсутствующей.
        ImGui::TextWrapped("%s", T("Select an object in the viewport or Hierarchy, or a file in Assets."));
        ImGui::End();
        return;
    }

    // Фокус мог остаться на том, чего уже нет (объект удалили, файл сняли с
    // выбора) — тогда показываем то, что есть: пустая панель при живом выборе
    // читается как поломка.
    if (m_focus == Focus::Asset && !hasAsset) m_focus = Focus::Object;
    if (m_focus == Focus::Object && !hasEntity) m_focus = Focus::Asset;

    if (m_focus == Focus::Asset) DrawAssetSection(host, assetKind);
    else DrawObjectSection(host);

    ImGui::End();
}

// Заголовок раздела: что именно правится. Без него вкладка «Ассет» с полями
// Albedo/Metallic ничем не отличается от материала, назначенного объекту, —
// а это разные вещи: здесь правится ФАЙЛ, общий для всех, кто им покрашен.
// Замок — В СТРОКЕ С ИМЕНЕМ, а не отдельной строкой над ним.
//
// Раньше под него отдавалась целая строка панели, при том что нажимают его
// редко и по конкретному поводу (перетащить файл из Assets в слот). Постоянная
// строка ради редкого действия съедала место у того, ради чего панель и
// открыта, — у полей.
//
// Попытка посадить его в строку заголовка уже была: кнопка рисовалась ПЕРЕД
// заголовком, а потом ImGui::SameLine возвращал курсор в начало той же строки.
// Не работало, и причина поучительная: заголовок начинался с ImGui::Spacing(),
// а Spacing — это ЭЛЕМЕНТ, и он переводит строку. Замок оставался на своей
// строке один, как будто SameLine не звали вовсе.
//
// Поэтому теперь замок рисует САМ заголовок, последним в своей строке: между
// «нарисовать имя» и «нарисовать замок» больше нечему вклиниться.
void InspectorPanel::DrawLockButton(EditorHost& host) {
    const bool locked = host.InspectorLocked();
    const float side = ImGui::GetFrameHeight();
    ImGui::SameLine(ImGui::GetContentRegionMax().x - side);
    ImGui::PushID("inspector_lock");
    const bool clicked = EditorIcons::IconOnlyButton(
            "lock",
            locked ? T("Unlock: the panel will follow the selection again")
                   : T("Lock: the panel will keep showing this while you pick something else "
                       "(for drag and drop)"),
            locked);
    ImGui::PopID();
    if (clicked) host.SetInspectorLocked(!locked);
}

void InspectorPanel::DrawSectionHeader(EditorHost& host, const char* icon, const char* kind,
                                       const std::string& name, const std::string& subtitle) {
    const float s = ImGui::GetTextLineHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    // Значок и имя — с тем же зазором, что и везде (см. EditorIcons::TextGap):
    // «полторы высоты строки» было своим числом в этом одном месте.
    EditorIcons::Overlay(p.x, p.y, s, icon, glm::vec3(0.62f, 0.72f, 0.85f));
    ImGui::Dummy(ImVec2(s + EditorIcons::TextGap(), s));
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::TextUnformatted(name.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("(%s)", kind);
    // Что это за вещь — при наведении на её тип: строкой под заголовком она
    // не помещалась в узкий инспектор и обрезалась на полуслове.
    if (!subtitle.empty()) EditorTheme::Hint(subtitle.c_str());
    DrawLockButton(host);
    ImGui::Separator();
    ImGui::Spacing();
}

InspectorPanel::AssetKind InspectorPanel::ClassifyAsset(const std::filesystem::path& path) {
    if (path.empty()) return AssetKind::None;
    const std::string ext = path.extension().string();
    if (ext == ".sagemat") return AssetKind::Material;
    if (ext == ".sageprefab") return AssetKind::Prefab;
    if (ext == ".obj" || ext == ".gltf" || ext == ".glb") return AssetKind::Model;
    if (ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac")
        return AssetKind::Audio;
    return AssetKind::Other;
}


// ============================================================================
//  Проигрыватель звукового файла
// ============================================================================
//
// Отвечает на вопрос «что это за звук» там же, где его задают, — в Assets.
// Раньше ответ стоил постановки объекта в сцену с компонентом Audio, то есть
// мусора в сцене ради проверки, тот ли это выстрел.

void InspectorPanel::StopAudioPreview(EditorHost& host) {
    m_audioScrub = {};
    if (!m_audioHandle) return;
    if (AudioEngine* audio = host.Audio()) audio->StopSound(m_audioHandle);
    m_audioHandle = 0;
}

void InspectorPanel::DrawAudioPlayer(EditorHost& host) {
    AudioEngine* audio = host.Audio();
    const std::string path = host.InspectedAssetPath().string();

    // СМЕНИЛСЯ ФАЙЛ — снимаем прежний звук и пересчитываем волну. Без первого
    // выбор второго файла играл бы поверх первого, без второго на новом файле
    // осталась бы чужая картинка.
    if (path != m_audioPath) {
        StopAudioPreview(host);
        m_audioPath = path;
        m_audioWave.clear();
        m_audioSeconds = 0.0f;
        m_audioStartAt = 0.0f;

        std::vector<float> samples;
        int rate = 0;
        // Путь отдаём КАК ЕСТЬ: ссылку проекта движок разрешает сам — и при
        // разборе, и при проигрывании, одной и той же дорогой.
        if (AudioEngine::DecodeToMono(path, samples, rate) && rate > 0 && !samples.empty()) {
            m_audioSeconds = (float)samples.size() / (float)rate;
            // Огибающая столбцами: в одном пикселе тысячи сэмплов, и рисовать
            // их поштучно нельзя. Берём минимум и максимум на столбец — так
            // видно и тихие места, и щелчки, а среднее их бы съело.
            constexpr int kColumns = 512;
            m_audioWave.reserve(kColumns);
            const size_t per = std::max<size_t>(1, samples.size() / kColumns);
            for (size_t i = 0; i < samples.size(); i += per) {
                float lo = samples[i], hi = samples[i];
                const size_t end = std::min(samples.size(), i + per);
                for (size_t k = i; k < end; ++k) {
                    lo = std::min(lo, samples[k]);
                    hi = std::max(hi, samples[k]);
                }
                m_audioWave.emplace_back(lo, hi);
            }
        } else {
            LOG_WARN("Audio") << "Волна не построена для '" << path
                              << "' — причина строкой выше";
        }
    }

    if (!audio || !audio->IsAvailable()) {
        ImGui::TextColored(ImVec4(0.95f, 0.7f, 0.4f, 1.0f), "%s",
                           T("No sound device — nothing will be heard here."));
        ImGui::TextDisabled("%s", T("The file itself is fine; the reason is in the log."));
        return;
    }

    const bool alive = m_audioHandle && audio->IsSoundAlive(m_audioHandle);
    const bool playing = alive && audio->IsSoundPlaying(m_audioHandle);
    // Доигравший звук отпускаем сам: дескриптор живёт, пока владелец его не
    // снял, и без этого второй «Играть» ничего бы не запустил.
    // Кроме паузы бегунка: её держит сам проигрыватель, и отпустить звук
    // посреди перетаскивания — значит потерять его при отпускании.
    if (alive && !playing && !m_audioLoop && !m_audioScrub.Dragging) StopAudioPreview(host);

    if (playing) {
        if (EditorIcons::Button("stop", T("Stop"))) StopAudioPreview(host);
    } else {
        if (EditorIcons::Button("play", T("Play"))) {
            StopAudioPreview(host);
            AudioEngine::SoundParams p;
            p.Volume = m_audioVolume;
            p.Loop = m_audioLoop;
            p.Spatial = false;   // слушаем ФАЙЛ, а не источник в сцене
            p.Cat = AudioEngine::Category::Sfx;
            m_audioHandle = audio->Play(path, p);
            // Бегунок сдвинули у остановленного звука — начинаем оттуда.
            if (m_audioHandle && m_audioStartAt > 0.0f) audio->SeekSound(m_audioHandle, m_audioStartAt);
            m_audioStartAt = 0.0f;
            if (!m_audioHandle) {
                LOG_ERROR("Audio") << "Проигрыватель: звук не запустился — '" << path
                                   << "' (причина строкой выше)";
            }
        }
    }
    ImGui::SameLine();
    if (ictl::Check(T("Loop##audioplayer"), &m_audioLoop) && alive) {
        // Смена зацикленности на лету: перезапускать звук ради галочки — значит
        // терять место, до которого дослушали.
        StopAudioPreview(host);
    }
    ImGui::SetNextItemWidth(140.0f);
    if (ImGui::SliderFloat(T("Volume##audioplayer"), &m_audioVolume, 0.0f, 1.0f) && alive) {
        audio->SetSoundVolume(m_audioHandle, m_audioVolume);
    }

    // --- Полоса времени -----------------------------------------------------
    const float length = alive && audio->SoundLength(m_audioHandle) > 0.0f
                             ? audio->SoundLength(m_audioHandle)
                             : m_audioSeconds;
    float position = m_audioScrub.Dragging ? m_audioScrub.Target
                   : alive                  ? audio->SoundPosition(m_audioHandle)
                                            : m_audioStartAt;
    if (length > 0.0f) {
        ImGui::SetNextItemWidth(-1.0f);
        // Бегунок ведёт себя как в любом проигрывателе: схватили — пауза,
        // тянут — движется только бегунок, отпустили — одна перемотка и
        // продолжение. Перемотка в каждом кадре при играющем звуке давала кашу
        // из обрывков (подробно — sage/audio/AudioScrub.h).
        ImGui::SliderFloat("##audiopos", &position, 0.0f, length, "%.2f s");
        const sage::audio::ScrubAction act =
            sage::audio::StepScrub(m_audioScrub, ImGui::IsItemActive(), position, playing);
        if (alive) {
            if (act.Pause) audio->SetSoundPaused(m_audioHandle, true);
            if (act.Seek) audio->SeekSound(m_audioHandle, act.SeekTo);
            if (act.Resume) audio->SetSoundPaused(m_audioHandle, false);
        } else if (act.Seek) {
            m_audioStartAt = act.SeekTo;
        }
        ImGui::TextDisabled(T("%.2f of %.2f s"), position, length);
    } else {
        ImGui::TextDisabled("%s", T("Length unknown — the file did not decode."));
    }

    // --- Волна --------------------------------------------------------------
    if (!m_audioWave.empty()) {
        const float height = 64.0f;
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const float width = std::max(64.0f, ImGui::GetContentRegionAvail().x);
        ImGui::Dummy(ImVec2(width, height));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p1(p0.x + width, p0.y + height);
        dl->AddRectFilled(p0, p1, ImGui::GetColorU32(ImVec4(0, 0, 0, 0.28f)), 4.0f);
        const float mid = p0.y + height * 0.5f;
        const ImU32 col = ImGui::GetColorU32(ImVec4(0.45f, 0.68f, 0.95f, 0.95f));
        dl->PushClipRect(p0, p1, true);
        for (int x = 0; x < (int)width; ++x) {
            const size_t i = (size_t)((float)x / width * (float)m_audioWave.size());
            if (i >= m_audioWave.size()) break;
            const float lo = m_audioWave[i].first, hi = m_audioWave[i].second;
            dl->AddLine(ImVec2(p0.x + (float)x, mid - hi * height * 0.5f),
                        ImVec2(p0.x + (float)x, mid - lo * height * 0.5f), col);
        }
        // Где мы сейчас — вертикальная черта. Она и делает волну полезной:
        // видно, к какому месту записи относится то, что слышно.
        if (length > 0.0f) {
            const float x = p0.x + width * std::clamp(position / length, 0.0f, 1.0f);
            dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y),
                        ImGui::GetColorU32(ImVec4(1.0f, 0.85f, 0.35f, 1.0f)), 1.5f);
        }
        dl->PopClipRect();
    }
}

void InspectorPanel::DrawObjectSection(EditorHost& host) {
    GameObject obj = host.InspectedObject();
    DrawObjectIdentity(host, obj);

    // Мультивыделение: правим первичную, но подсказываем размер набора
    // (гизмо двигает все; Delete/Duplicate — по всем выбранным).
    if (host.Selection().All().size() > 1) {
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), T("%zu selected — editing the primary one"),
                           host.Selection().All().size());
        ImGui::Separator();
    }
    DrawEntityProperties(host);
}

void InspectorPanel::DrawAssetSection(EditorHost& host, AssetKind kind) {
    const std::filesystem::path& path = host.InspectedAssetPath();
    const std::string name = path.filename().string();

    switch (kind) {
        case AssetKind::Material:
            DrawSectionHeader(host, "material", T("material"), name,
                              T("A file on disk — the change affects EVERY object using this material."));
            DrawMaterialEditor(host);
            break;
        case AssetKind::Prefab:
            DrawSectionHeader(host, "cube", T("prefab"), name,
                              T("A subtree template: double-clicking in Assets places a copy into the scene."));
            DrawPrefabPreview(host);
            break;
        case AssetKind::Model:
            DrawSectionHeader(host, "model", T("model"), name,
                              T("Import settings are baked into the mesh on load."));
            DrawModelImportEditor(host);
            break;
        case AssetKind::Audio:
            DrawSectionHeader(host, "play", T("sound"), name,
                              T("Listen to it right here — no need to put it on an object first."));
            DrawAudioPlayer(host);
            break;
        default: {
            // Для остальных типов редактора нет — но пустая вкладка выглядит как
            // поломка, поэтому показываем то, что известно о файле.
            DrawSectionHeader(host, "file", T("file"), name, path.string());
            std::error_code ec;
            const auto size = std::filesystem::file_size(path, ec);
            if (!ec) ImGui::TextDisabled(T("Size: %llu bytes"), (unsigned long long)size);
            ImGui::Spacing();
            ImGui::TextDisabled("%s", T("There is no editor for this file type."));
            ImGui::TextDisabled("%s", T("Materials (.sagemat) and models (.obj/.gltf/.glb)"));
            ImGui::TextDisabled("%s", T("and are edited right here."));
            break;
        }
    }
}
