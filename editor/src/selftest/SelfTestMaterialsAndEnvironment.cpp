#include "SelfTestCommon.h"

bool EditorLayer::SelfTestMaterialsAndEnvironment() {
    bool ok = true;
    // --- Материалы: правка разделяемого экземпляра + назначение + сохранение
    // сцены + перезагрузка => путь и albedo восстановлены ---
    if (ok) {
        std::string matPath = (m_assetsCwd / "selftest_mat.sagemat").string();
        auto material = ResourceManager::Instance().GetMaterial(matPath);
        material->Albedo = {0.1f, 0.2f, 0.9f};
        try {
            material->SaveToFile(matPath);
        } catch (const std::exception& e) {
            LOG_ERROR("Editor") << "SELFTEST: material save failed: " << e.what();
            ok = false;
        }
        if (ok) {
            GameObject cube = m_scene->FindByName("Green Cube");
            MeshRendererComponent& mr = cube.Renderer();
            mr.MaterialPath = matPath;
            mr.MaterialPtr = material;

            fs::path scenePath = m_project.ScenesDir() / "selftest_mat.sage";
            if (!SaveSceneToFile(scenePath) || !LoadSceneFromFile(scenePath)) ok = false;
            if (ok) {
                MeshRendererComponent& reloaded = m_scene->FindByName("Green Cube").Renderer();
                bool pathOk = reloaded.MaterialPath == matPath;
                bool albedoOk = reloaded.MaterialPtr &&
                                std::abs(reloaded.MaterialPtr->Albedo.b - 0.9f) < 0.001f;
                if (!pathOk || !albedoOk) {
                    LOG_ERROR("Editor") << "SELFTEST: material round-trip failed (path "
                                        << pathOk << ", albedo " << albedoOk << ")";
                    ok = false;
                }
                // Убираем материал, чтобы дальнейшие проверки шли по прежнему сценарию.
                if (ok) {
                    reloaded.MaterialPath.clear();
                    reloaded.MaterialPtr = nullptr;
                }
            }
        }
    }

    // --- Материал НАЗНАЧАЕТСЯ ТАК ЖЕ, КАК В РЕДАКТОРЕ, и правится из панели ---
    //
    // Ровно этот путь и был сломан. Сущность держит ссылку ОТНОСИТЕЛЬНО
    // ПРОЕКТА (Project::AssetRef — так она уезжает в .sage), а панель ассетов
    // открывает материал НАСТОЯЩИМ путём в файловой системе. Пока ключом кэша
    // был путь «как дали», на один файл заводилось два объекта Material:
    // редактор правил свой, рендер рисовал свой, и правки материала не
    // применялись НИКОГДА — ни к одному полю.
    //
    // Проверка идёт по настоящим операциям редактора: ApplyAssetToEntity — то,
    // что делает бросок материала на объект, а GetMaterial(полный путь) — то,
    // что делает редактор материалов при выборе файла в Assets.
    if (ok) {
        const fs::path matFile = m_assetsCwd / "selftest_assign.sagemat";
        Material authored;
        authored.Albedo = {0.9f, 0.1f, 0.1f};
        authored.Metallic = 0.25f;
        authored.Roughness = 0.75f;
        try {
            authored.SaveToFile(matFile.string());
        } catch (const std::exception& e) {
            LOG_ERROR("Editor") << "SELFTEST: не записался материал: " << e.what();
            ok = false;
        }

        GameObject cube = ok ? m_scene->FindByName("Green Cube") : GameObject{};
        if (ok && !cube.Valid()) {
            LOG_ERROR("Editor") << "SELFTEST: нет объекта для назначения материала";
            ok = false;
        }
        if (ok && !ApplyAssetToEntity(cube.Id(), matFile)) {
            LOG_ERROR("Editor") << "SELFTEST: материал не назначился объекту";
            ok = false;
        }
        if (ok) {
            MeshRendererComponent& mr = cube.Renderer();
            // Ссылка обязана быть относительной: абсолютный путь уехал бы в
            // .sage и не открылся бы ни на другой машине, ни после переноса.
            const bool refRelative = !mr.MaterialPath.empty() &&
                                     !fs::path(mr.MaterialPath).is_absolute();
            // А теперь — тот же файл глазами панели ассетов.
            std::shared_ptr<Material> asPanelSeesIt =
                ResourceManager::Instance().GetMaterial(matFile.string());
            const bool sameObject = asPanelSeesIt && asPanelSeesIt == mr.MaterialPtr;
            if (!refRelative || !sameObject) {
                LOG_ERROR("Editor") << "SELFTEST: материал раздвоился между панелью и сценой "
                                    << "(ссылка '" << mr.MaterialPath << "', относительная "
                                    << refRelative << ", один объект " << sameObject << ")";
                ok = false;
            }

            // Правка «ползунком» в редакторе материалов — и она обязана дойти
            // до того, чем красится объект. EffectiveColor — то же самое, что
            // читает рендер.
            if (ok) {
                asPanelSeesIt->Albedo = {0.1f, 0.2f, 0.95f};
                const glm::vec3 shown = EffectiveColor(mr);
                if (std::abs(shown.b - 0.95f) > 0.001f || shown.r > 0.2f) {
                    LOG_ERROR("Editor") << "SELFTEST: правка материала не дошла до объекта ("
                                        << shown.r << ", " << shown.g << ", " << shown.b << ")";
                    ok = false;
                }
            }

            // И сохранение: записали, выбросили из кэша, прочитали заново.
            if (ok) {
                try {
                    asPanelSeesIt->SaveToFile(matFile.string());
                } catch (const std::exception& e) {
                    LOG_ERROR("Editor") << "SELFTEST: материал не сохранился: " << e.what();
                    ok = false;
                }
            }
            if (ok) {
                const Material reread = Material::LoadFromFile(matFile.string());
                const bool kept = std::abs(reread.Albedo.b - 0.95f) < 0.001f &&
                                  std::abs(reread.Metallic - 0.25f) < 0.001f &&
                                  std::abs(reread.Roughness - 0.75f) < 0.001f;
                if (!kept) {
                    LOG_ERROR("Editor") << "SELFTEST: сохранённый материал прочитался иначе";
                    ok = false;
                }
            }
            // Возвращаем объект как был: дальше идут проверки, рассчитанные на
            // прежнюю сцену.
            mr.MaterialPath.clear();
            mr.MaterialPtr = nullptr;
        }
    }

    // --- Примитивы + атмосфера (скайбокс/туман): переживают save/load ---
    if (ok) {
        GameObject probe = m_scene->FindByName("Red Cube");
        if (probe.Valid()) {
            MeshRendererComponent& mr = probe.Renderer();
            mr.Ref = MeshRef{MeshRef::Type::Sphere, ""};
            mr.MeshPtr = ResourceManager::Instance().GetPrimitive(MeshRef::Type::Sphere);
        }
        m_scene->Lighting.Fog.Enabled = true;
        m_scene->Lighting.Fog.Color = {0.1f, 0.4f, 0.7f};
        m_scene->Lighting.Skybox.TopColor = {0.05f, 0.1f, 0.3f};

        fs::path scenePath = m_project.ScenesDir() / "selftest_env.sage";
        if (!SaveSceneToFile(scenePath) || !LoadSceneFromFile(scenePath)) ok = false;
        if (ok) {
            GameObject reloaded = m_scene->FindByName("Red Cube");
            bool meshOk = reloaded.Valid() && reloaded.Renderer().Ref.type == MeshRef::Type::Sphere &&
                          reloaded.Renderer().MeshPtr != nullptr;
            bool fogOk = m_scene->Lighting.Fog.Enabled &&
                         std::abs(m_scene->Lighting.Fog.Color.b - 0.7f) < 0.001f;
            bool skyOk = m_scene->Lighting.Skybox.Enabled &&
                         std::abs(m_scene->Lighting.Skybox.TopColor.b - 0.3f) < 0.001f;
            if (!meshOk || !fogOk || !skyOk) {
                LOG_ERROR("Editor") << "SELFTEST: primitive/environment round-trip failed (mesh "
                                    << meshOk << ", fog " << fogOk << ", sky " << skyOk << ")";
                ok = false;
            }
        }
    }

    return ok;
}
