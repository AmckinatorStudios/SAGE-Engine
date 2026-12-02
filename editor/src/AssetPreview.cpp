#include "AssetPreview.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <future>
#include <system_error>
#include <unordered_map>

#include "sage/render/ModelMaterial.h"
#include "sage/render/ResourceManager.h"
#include "sage/render/AlphaBleed.h"
#include "sage/render/ModelLoader.h"
#include "sage/render/Texture.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <glm/gtc/matrix_transform.hpp>

#include "sage/app/Application.h"
#include "sage/core/Config.h"
#include "sage/ecs/RenderBatch.h"
#include "sage/render/Material.h"
#include "sage/render/Mesh.h"
#include "sage/render/ResourceManager.h"
#include "sage/render/ScenePasses.h"
#include "sage/scene/Prefab.h"
#include "sage/rhi/GraphicsDevice.h"
#include "sage/scene/Components.h"
#include "sage/scene/Scene.h"
#include "sage/assets/AssetDatabase.h"

namespace {

// Студийный свет превью — ФИКСИРОВАННЫЙ, а не из текущей сцены.
//
// Так и надо: материал настраивают, чтобы он выглядел правильно ВООБЩЕ, а не
// при том освещении, которое сейчас в уровне. Судить о нём под чужим закатным
// солнцем — значит перекрасить его, а потом обнаружить, что днём он серый.
LightingEnvironment StudioLight() {
    LightingEnvironment env;
    env.Sun.Direction = glm::normalize(glm::vec3(-0.4f, -0.7f, -0.55f));
    env.Sun.Color = glm::vec3(1.0f, 0.97f, 0.92f);
    env.Sun.Intensity = 2.6f;
    env.AmbientStrength = 0.55f;
    // Полусферический ambient: холодное небо сверху, тёплая земля снизу. На
    // плоском сером фоне металл и диэлектрик выглядят почти одинаково — вся
    // разница между ними в том, ЧТО они отражают.
    env.SkyColor = glm::vec3(0.45f, 0.58f, 0.78f);
    env.GroundColor = glm::vec3(0.24f, 0.20f, 0.17f);
    env.Fog.Enabled = false;
    // Небо превью включено: оно и есть то, что отражает металл.
    env.Skybox.Enabled = true;
    env.Skybox.TopColor = glm::vec3(0.20f, 0.34f, 0.62f);
    env.Skybox.HorizonColor = glm::vec3(0.78f, 0.80f, 0.86f);
    env.Skybox.Intensity = 1.0f;
    return env;
}

float ModelFitRadius(const Mesh& mesh) {
    // Запас вокруг ограничивающей сферы при начальном расстоянии камеры.
    return std::max(mesh.BoundsRadius(), 1e-4f) * 1.2f;
}

} // namespace

void AssetPreview::Init() {
    if (m_ready) return;
    m_sphere = ResourceManager::Instance().GetPrimitive(MeshRef::Type::Sphere);
    if (!m_sky) m_sky.emplace();
    // Куб окружения снимается ОДИН раз: небо превью не меняется, и пересъёмка
    // его каждый кадр стоила бы шести проходов там, где нужен ноль.
    m_reflections.SetEnabled(true);
    m_reflections.UpdateSky(*m_sky, StudioLight());
    m_ready = m_sphere != nullptr;
}

// Кэш материалов моделей — НЕ функциональная статика.
//
// Материал держит текстуры, текстура — имя объекта OpenGL, а её деструктор
// зовёт glDeleteTextures. Статика внутри функции умирает в самом конце, на
// выходе из программы: контекста к этому моменту уже нет, и удаление уходит в
// адрес, которого не существует. Редактор именно так и падал — молча, БЕЗ
// отчёта о падении, потому что валился уже после main, при разборе глобальных
// объектов. Снаружи это выглядело так: закрыл редактор с моделью в сцене —
// «программа завершилась некорректно».
//
// Кэш живёт здесь, а чистит его Shutdown (см. ниже) — то есть пока контекст
// ещё жив и удалять текстуры есть чем.
namespace {
std::unordered_map<std::string, std::vector<std::shared_ptr<Material>>>& ModelMaterialCache() {
    static std::unordered_map<std::string, std::vector<std::shared_ptr<Material>>> cache;
    return cache;
}
} // namespace

void AssetPreview::Shutdown() {
    // Первым делом — материалы моделей: в них текстуры, и отпустить их надо
    // при живом контексте (см. ModelMaterialCache).
    ModelMaterialCache().clear();
    m_modelJobs.clear();   // дождаться фоновых разборов: их результат уже некуда класть
    m_fbo.reset();
    m_outFbo.reset();
    m_outputs.clear();
    m_post.reset();
    m_sphere.reset();
    m_shapeMesh.reset();
    m_sky.reset();
    m_reflections = sage::render::ReflectionSystem{};
    m_ready = false;
}

void AssetPreview::Orbit(float dYaw, float dPitch) {
    m_yaw += dYaw;
    m_pitch = std::clamp(m_pitch + dPitch, -85.0f, 85.0f);
}

void AssetPreview::Zoom(float delta) {
    m_distance = std::clamp(m_distance * (delta > 0 ? 0.88f : 1.14f), 1.2f, 12.0f);
}

void AssetPreview::ResetView() {
    m_yaw = 35.0f;
    m_pitch = 20.0f;
    m_distance = 3.0f;
}

uint64_t AssetPreview::RenderMaterial(const std::shared_ptr<Material>& material, int size,
                                      const std::string& key) {
    Init();
    if (!m_sphere) return 0;
    return Render(m_sphere, {material}, size, 1.0f, key);
}

uint64_t AssetPreview::RenderMaterial(const std::shared_ptr<Material>& material, int width, int height,
                                      MeshRef::Type shape, bool flat) {
    Init();
    if (!m_sphere) return 0;
    if (!m_shapeMesh || m_shapeType != shape || m_shapeFlat != flat) {
        sage::render::PrimitiveParams params;
        params.Flat = flat;
        m_shapeMesh = ResourceManager::Instance().GetPrimitive(shape, params);
        m_shapeType = shape;
        m_shapeFlat = flat;
    }
    if (!m_shapeMesh) return 0;
    // Вписывание — ОТНОСИТЕЛЬНО ШАРА: шар остаётся ровно таким, каким был
    // всегда, а куб, цилиндр и капсула — в той же мере, не вылезая из кадра.
    const float fit = m_shapeMesh->BoundsRadius() / m_sphere->BoundsRadius();
    return Render(m_shapeMesh, {material}, width, height, fit, std::string());
}

uint64_t AssetPreview::RenderMesh(const std::shared_ptr<Mesh>& mesh, int size,
                                  const std::string& key,
                                  const std::vector<std::shared_ptr<Material>>& materials) {
    Init();
    if (!mesh) return 0;
    return Render(mesh, materials, size, ModelFitRadius(*mesh), key);
}

const std::vector<std::shared_ptr<Material>>& AssetPreview::MaterialsForModel(
    const std::string& path) {
    std::unordered_map<std::string, std::vector<std::shared_ptr<Material>>>& cache =
        ModelMaterialCache();
    // ПЕРЕЧИТАЛИ МОДЕЛЬ — РАЗБОР УСТАРЕЛ. Материалы вынуты из файла один раз и
    // лежат здесь по пути; переэкспортировав модель из 3D-редактора с другими
    // картами, человек видел бы в превью прежние. Сверяться с поколением
    // ресурсов дешевле, чем держать здесь свои времена правки (см.
    // ResourceManager::AssetsGeneration).
    static uint64_t cachedGen = 0;
    const uint64_t gen = ResourceManager::Instance().AssetsGeneration();
    if (gen != cachedGen) {
        cachedGen = gen;
        cache.clear();
    }
    auto it = cache.find(path);
    if (it != cache.end()) return it->second;

    // Картинки, встроенные в .glb, ExtractMaterials распаковывает в файлы. Класть
    // их РЯДОМ С МОДЕЛЬЮ нельзя: обложка — действие пассивное, человек просто
    // открыл папку, а движок насорил бы в ней png-шками (и в чужой папке, куда
    // писать вообще не звали). Поэтому у превью свой временный каталог.
    std::error_code ec;
    const std::filesystem::path cacheDir =
        std::filesystem::temp_directory_path() / "sage_preview_textures";
    std::filesystem::create_directories(cacheDir, ec);

    std::vector<std::shared_ptr<Material>> materials;
    for (const ModelLoader::ExtractedMaterial& extracted :
         ModelLoader::ExtractMaterials(path, cacheDir.string()).Materials) {
        // Порядок сохраняется даже для непрочитавшихся материалов (nullptr):
        // индекс здесь — индекс из разметки меша, и сжать список значило бы
        // покрасить части модели чужими материалами.
        if (!extracted.Found) { materials.push_back(nullptr); continue; }
        auto material = std::make_shared<Material>();
        material->Albedo = extracted.Albedo;
        material->Emissive = extracted.Emissive;
        material->EmissiveStrength = extracted.EmissiveStrength;
        material->Metallic = extracted.Metallic;
        material->Roughness = extracted.Roughness;
        material->Opacity = extracted.Opacity;
        material->TexturePath = extracted.AlbedoMap;
        material->NormalMapPath = extracted.NormalMap;
        material->MetallicMapPath = extracted.MetallicMap;
        material->RoughnessMapPath = extracted.RoughnessMap;
        material->AOMapPath = extracted.AOMap;
        material->EmissiveMap = extracted.EmissiveMap;
        // Вырез и двусторонность — как в сцене (ModelMaterialImport.cpp):
        // иначе листва на превью квадратная, хотя в сцене вырезана.
        if (extracted.AlphaMode == 1) material->Render.AlphaCutoff = extracted.AlphaCutoff;
        if (extracted.DoubleSided) material->Render.Cull = CullFaces::None;
        if (extracted.AlphaMode == 1 && extracted.DoubleSided) material->Render.Translucency = 0.5f;
        material->Render.Unlit = extracted.Unlit;
        ResourceManager::Instance().ResolveMaterialTextures(*material);
        materials.push_back(std::move(material));
    }
    // И пустой ответ кэшируется: иначе файл разбирался бы каждый кадр.
    return cache.emplace(path, std::move(materials)).first->second;
}

// --- Обложка модели фоном ----------------------------------------------------

namespace {

// Всё, что нужно для обложки, собранное БЕЗ видеокарты.
struct CoverImage {
    std::vector<unsigned char> Pixels;
    int W = 0;
    int H = 0;
};

struct CoverMap {
    std::string ModelLoader::ExtractedMaterial::* Path;
    std::shared_ptr<Texture> Material::* Target;
    bool Srgb;
    int MaxSide;
};

constexpr std::array<CoverMap, 6> kCoverMaps{{
    {&ModelLoader::ExtractedMaterial::AlbedoMap, &Material::AlbedoTex, true, 512},
    {&ModelLoader::ExtractedMaterial::NormalMap, &Material::NormalTex, false, 256},
    {&ModelLoader::ExtractedMaterial::MetallicMap, &Material::MetallicTex, false, 256},
    {&ModelLoader::ExtractedMaterial::RoughnessMap, &Material::RoughnessTex, false, 256},
    {&ModelLoader::ExtractedMaterial::AOMap, &Material::AOTex, false, 256},
    {&ModelLoader::ExtractedMaterial::EmissiveMap, &Material::EmissiveTex, true, 256},
}};

struct ModelCoverData {
    bool Ok = false;
    sage::render::MeshData Mesh;
    struct Mat {
        ModelLoader::ExtractedMaterial Source;
        std::array<CoverImage, kCoverMaps.size()> Images;
    };
    std::vector<Mat> Materials;
};

ModelCoverData LoadModelCoverData(const std::string& file, const std::string& scratchDir) {
    ModelCoverData out;
    try {
        out.Mesh = ModelLoader::LoadMeshData(file);
    } catch (const std::exception&) {
        return out;   // причину покажет обычная загрузка, если модель поставят в сцену
    }
    out.Ok = !out.Mesh.Empty();
    if (!out.Ok) return out;
    for (ModelLoader::ExtractedMaterial& ex :
         ModelLoader::ExtractMaterials(file, scratchDir).Materials) {
        ModelCoverData::Mat m;
        for (size_t i = 0; i < kCoverMaps.size(); ++i) {
            const CoverMap& map = kCoverMaps[i];
            const std::string& path = ex.*map.Path;
            CoverImage image;
            if (path.empty() || !ResourceManager::DecodeImageFile(path, image.Pixels, image.W, image.H))
                continue;
            if (map.Target == &Material::AlbedoTex && ex.AlphaMode == 1 && ex.AlphaCutoff > 0.0f)
                sage::render::BleedTransparentColor(image.Pixels, image.W, image.H);
            while (std::max(image.W, image.H) > map.MaxSide) {
                std::vector<unsigned char> half;
                ResourceManager::DownscaleRGBA(image.Pixels, image.W, image.H, half, image.W, image.H);
                image.Pixels = std::move(half);
            }
            m.Images[i] = std::move(image);
        }
        m.Source = std::move(ex);
        out.Materials.push_back(std::move(m));
    }
    return out;
}

} // namespace

struct AssetPreview::ModelCoverJob {
    std::future<ModelCoverData> Future;
};

uint64_t AssetPreview::RenderModelCover(const std::string& path, int size, const std::string& key,
                                        bool& pending) {
    pending = false;
    auto it = m_modelJobs.find(path);
    if (it == m_modelJobs.end()) {
        // Не больше двух разборов разом: остальные ядра нужны кадру, а папка
        // набора — это сотни моделей, и все они разом положили бы машину.
        int running = 0;
        for (const auto& kv : m_modelJobs) running += kv.second->Future.valid() ? 1 : 0;
        pending = true;
        if (running >= 2) return 0;
        // Путь, который откроется: разрешает его главный поток (база ассетов
        // живёт здесь), фоновый получает готовую строку.
        const std::string file = sage::AssetDatabase::Instance().LocatePath(path);
        std::error_code ec;
        const std::filesystem::path scratch = std::filesystem::temp_directory_path() /
                                              "sage_preview_textures" /
                                              std::to_string(std::hash<std::string>{}(file));
        std::filesystem::create_directories(scratch, ec);
        auto job = std::make_shared<ModelCoverJob>();
        auto* context = sage::EngineContext::CurrentOrNull();
        // Shutdown ждёт эти futures до сноса контекста; импортёры выбираются
        // из того же контекста, что и запрос превью, а не из другого потока.
        job->Future = std::async(std::launch::async, [context, file, scratchDir = scratch.string()] {
            sage::EngineContextBinding binding(context);
            return LoadModelCoverData(file, scratchDir);
        });
        m_modelJobs.emplace(path, std::move(job));
        return 0;
    }
    ModelCoverJob& job = *it->second;
    if (job.Future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        pending = true;
        return 0;
    }
    ModelCoverData data = job.Future.get();
    m_modelJobs.erase(it);   // разобранное нужно ровно на один снимок
    if (!data.Ok) return 0;

    Init();
    auto mesh = std::make_shared<Mesh>(data.Mesh.Vertices, data.Mesh.Indices, data.Mesh.Submeshes,
                                       /*keepCpuData=*/false);
    std::vector<std::shared_ptr<Material>> materials;
    for (const ModelCoverData::Mat& m : data.Materials) {
        const auto& ex = m.Source;
        if (!ex.Found) { materials.push_back(nullptr); continue; }
        auto material = std::make_shared<Material>();
        material->Albedo = ex.Albedo;
        material->Emissive = ex.Emissive;
        material->EmissiveStrength = ex.EmissiveStrength;
        material->Metallic = ex.Metallic;
        material->Roughness = ex.Roughness;
        material->Opacity = ex.Opacity;
        if (ex.AlphaMode == 1) material->Render.AlphaCutoff = ex.AlphaCutoff;
        if (ex.DoubleSided) material->Render.Cull = CullFaces::None;
        if (ex.AlphaMode == 1 && ex.DoubleSided) material->Render.Translucency = 0.5f;
        material->Render.Unlit = ex.Unlit;
        material->Render.UVScaleX = ex.UVScale.x;
        material->Render.UVScaleY = ex.UVScale.y;
        if (ex.NearestFilter) material->Render.Filter = MaterialRender::Filtering::Nearest;
        const auto filter = ex.NearestFilter ? TextureFilter::Nearest : TextureFilter::Trilinear;
        for (size_t i = 0; i < kCoverMaps.size(); ++i) {
            const CoverImage& image = m.Images[i];
            const CoverMap& map = kCoverMaps[i];
            if (!image.Pixels.empty())
                (*material).*map.Target = std::make_shared<Texture>(
                    image.Pixels.data(), image.W, image.H, filter, !ex.NearestFilter, map.Srgb);
        }
        materials.push_back(std::move(material));
    }
    return Render(mesh, materials, size, ModelFitRadius(*mesh), key);
}

void AssetPreview::ReleaseTarget(const std::string& key) {
    m_outputs.erase(key);
}

// Смена проекта: все именованные буферы — прочь (см. заголовок).
void AssetPreview::ForgetProject() {
    m_outputs.clear();
    // Разборы моделей старого проекта: пути у нового проекта свои, и ответ
    // для «assets/tree.fbx» прошлого проекта лёг бы обложкой чужому файлу.
    m_modelJobs.clear();
}

uint64_t AssetPreview::Render(const std::shared_ptr<Mesh>& mesh,
                              const std::vector<std::shared_ptr<Material>>& materials, int size,
                              float fitRadius, const std::string& key) {
    return Render(mesh, materials, size, size, fitRadius, key);
}

uint64_t AssetPreview::Render(const std::shared_ptr<Mesh>& mesh,
                              const std::vector<std::shared_ptr<Material>>& materials, int width, int height,
                              float fitRadius, const std::string& key) {
    if (!mesh) return 0;

    // Сцена превью строится заново каждый кадр и живёт один вызов. Это дёшево
    // (одна сущность) и избавляет от целого класса ошибок: превью не может
    // «залипнуть» на прошлом материале, потому что помнить ему нечем.
    Scene scene("preview");
    GameObject obj = scene.CreateObject("Preview");
    MeshRendererComponent& mr = obj.Renderer();
    mr.MeshPtr = mesh;
    mr.Ref.type = MeshRef::Type::Sphere;

    std::shared_ptr<Material> first;
    for (const std::shared_ptr<Material>& m : materials) {
        if (m) { first = m; break; }
    }
    if (first) {
        mr.MaterialPtr = first;
        mr.MaterialPath = "preview";
        // Части модели — по своим материалам: обложка обязана показывать то же,
        // что человек увидит, поставив модель в сцену. Разметки нет (шарик
        // материала, одноматериальная модель) — слоты не нужны, всё красится
        // материалом объекта.
        if (mesh->HasExplicitSubmeshes()) {
            const std::vector<sage::render::Submesh>& subs = mesh->Submeshes();
            mr.Slots.resize(subs.size());
            for (size_t i = 0; i < subs.size(); ++i) {
                const int index = subs[i].Material;
                if (index < 0 || (size_t)index >= materials.size() || !materials[(size_t)index])
                    continue;
                mr.Slots[i].Path = "preview";
                mr.Slots[i].Ptr = materials[(size_t)index];
            }
        }
    } else {
        mr.Color = glm::vec3(0.78f, 0.78f, 0.80f);
    }
    return RenderScene(scene, width, height, fitRadius, mesh->BoundsCenter(), key);
}

uint64_t AssetPreview::RenderPrefab(const std::string& path, int size, const std::string& key) {
    Init();
    if (path.empty()) return 0;

    // Префаб — мини-сцена, и ставится он в превью тем же InstantiatePrefab, что
    // и в настоящую сцену. Отдельный «облегчённый разбор для картинки» означал
    // бы второй загрузчик префабов, который надо держать в согласии с первым, —
    // и обложка расходилась бы с тем, что человек получит, положив префаб в мир.
    Scene scene("prefab-preview");
    if (sage::scene::InstantiatePrefab(scene, path) < 0) return 0;

    // Меши восстанавливает не сериализатор, а ResourceManager по MeshRef —
    // без этого шага превью было бы пустым кадром (сущности есть, рисовать
    // нечего).
    glm::vec3 lo(std::numeric_limits<float>::max());
    glm::vec3 hi(std::numeric_limits<float>::lowest());
    bool anyGeometry = false;
    scene.Registry().view<MeshRendererComponent>().each(
        [&](entt::entity e, MeshRendererComponent& mr) {
            if (!mr.MeshPtr) {
                if (mr.Ref.type == MeshRef::Type::Model && !mr.Ref.path.empty())
                    mr.MeshPtr = ResourceManager::Instance().GetModel(mr.Ref.path, mr.Ref.part);
                else if (mr.Ref.type != MeshRef::Type::None)
                    mr.MeshPtr = ResourceManager::Instance().GetPrimitive(mr.Ref.type, mr.Ref.prim);
            }
            if (!mr.MaterialPtr && !mr.MaterialPath.empty())
                mr.MaterialPtr = ResourceManager::Instance().GetMaterial(mr.MaterialPath);
            if (!mr.MeshPtr) return;

            // Габариты — по МИРОВЫМ углам коробки каждого меша: префаб из
            // нескольких деталей должен влезать в кадр целиком, а его детали
            // стоят не в начале координат.
            const glm::mat4 world = scene.WorldMatrix(e);
            const glm::vec3 bmin = mr.MeshPtr->BoundsMin();
            const glm::vec3 bmax = mr.MeshPtr->BoundsMax();
            for (int corner = 0; corner < 8; ++corner) {
                const glm::vec3 local((corner & 1) ? bmax.x : bmin.x, (corner & 2) ? bmax.y : bmin.y,
                                      (corner & 4) ? bmax.z : bmin.z);
                const glm::vec3 p = glm::vec3(world * glm::vec4(local, 1.0f));
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
            }
            anyGeometry = true;
        });

    if (!anyGeometry) return 0;   // префаб без видимой геометрии — обложке взяться неоткуда

    const glm::vec3 center = (lo + hi) * 0.5f;
    const float radius = std::max(glm::length(hi - lo) * 0.5f, 0.05f);
    return RenderScene(scene, size, radius, center, key);
}

uint64_t AssetPreview::RenderLiveScene(Scene& scene, int size, const glm::vec3& focus, float fitRadius,
                                       const std::string& key) {
    Init();
    return RenderScene(scene, size, fitRadius, focus, key);
}

uint64_t AssetPreview::RenderScene(Scene& scene, int width, int height, float fitRadius,
                                   const glm::vec3& focus, const std::string& key) {
    width = std::clamp(width, 32, 2048);
    height = std::clamp(height, 32, 2048);
    // КАДР НЕ КВАДРАТНЫЙ — проекция по его сторонам, иначе шар в широком
    // превью становится эллипсом. Вписывание — по МЕНЬШЕЙ стороне: в узком и
    // высоком кадре камера отходит, чтобы форма не обрезалась по бокам.
    const float aspect = (float)width / (float)height;
    const float yaw = glm::radians(m_yaw);
    const float pitch = glm::radians(m_pitch);
    const float dist = m_distance * fitRadius / std::min(1.0f, aspect);
    const glm::vec3 eye = focus + glm::vec3(dist * std::cos(pitch) * std::sin(yaw),
                                            dist * std::sin(pitch),
                                            dist * std::cos(pitch) * std::cos(yaw));
    const glm::mat4 view = glm::lookAt(eye, focus, glm::vec3(0.0f, 1.0f, 0.0f));
    const float nearClip = std::min(0.05f, dist * 0.05f);
    const glm::mat4 proj =
        glm::perspective(glm::radians(35.0f), aspect, nearClip, dist * 8.0f + 10.0f);
    return RenderSceneView(scene, width, height, view, proj, eye, glm::vec3(0.13f, 0.14f, 0.17f), key);
}

uint64_t AssetPreview::RenderSceneView(Scene& scene, int width, int height, const glm::mat4& view,
                                       const glm::mat4& proj, const glm::vec3& eye, const glm::vec3& clearColor,
                                       const std::string& key) {
    Init();
    width = std::clamp(width, 32, 2048);
    height = std::clamp(height, 32, 2048);
    // Превью сглаживается и при выключенном MSAA основного вьюпорта.
    const int samples = std::max(4, sage::render::SceneSamples(sage::EngineConfig::Get()));
    if (!m_fbo || m_requestedSamples != samples) {
        m_fbo.emplace(width, height, samples);
        m_requestedSamples = samples;
    } else {
        m_fbo->Resize(width, height);
    }
    Framebuffer& target = *m_fbo;
    target.Bind();

    sage::rhi::GraphicsDevice& device = sage::Application::Get().Device();
    device.SetClearColor(clearColor.x, clearColor.y, clearColor.z, 1.0f);
    device.Clear();

    const LightingEnvironment env = StudioLight();
    sage::render::SceneColorInput input;
    input.View = view;
    input.Proj = proj;
    input.ViewPos = eye;
    input.Env = &env;
    // Ни теней, ни отсечения перекрытием: один объект в пустоте, и тень ему не
    // на что отбрасывать. Проход теней здесь стоил бы столько же, сколько само
    // превью, и не давал бы ничего.
    input.Shadows = ShadowBinding();
    input.ShadingMode = 0;
    input.OcclusionCulling = false;
    input.Time = 0.0f;   // анимированные материалы в превью стоят на месте
    input.Reflection = m_reflections.Binding(width, height);

    sage::render::RenderSceneColor(scene, m_batch, input);
    target.Resolve();

    // Вывод — как у вьюпорта: тон-маппинг и sRGB. Пустой тракт означает
    // «только тон-маппинг» (PostChain::Completed).
    Framebuffer* out = nullptr;
    if (key.empty()) {
        if (!m_outFbo) m_outFbo.emplace(width, height);
        out = &*m_outFbo;
    } else {
        auto it = m_outputs.find(key);
        if (it == m_outputs.end()) it = m_outputs.emplace(key, Framebuffer(width, height)).first;
        out = &it->second;
    }
    out->Resize(width, height);
    if (!m_post) m_post = std::make_unique<sage::render::PostFX>();
    out->Bind();
    m_post->ResetHistory();
    m_post->Render(target.ColorTexture(), target.DepthTexture(), width, height, proj, view,
                   sage::render::PostChain{}, out, 0, 0, width, height);

    device.BindDefaultFramebuffer();
    return out->NativeColorTexture();
}
