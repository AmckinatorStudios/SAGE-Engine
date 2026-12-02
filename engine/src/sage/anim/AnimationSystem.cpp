#include "sage/anim/AnimationSystem.h"

#include "sage/ecs/RenderComponents.h"
#include "sage/core/Profiler.h"

#include <algorithm>
#include <cmath>
#include <exception>

#include "sage/core/Log.h"
#include "sage/anim/ClipFile.h"
#include "sage/assets/AssetDatabase.h"
#include "sage/render/ResourceManager.h"
#include "sage/anim/IK.h"
#include "sage/render/SkinnedModel.h"
#include "sage/scene/Components.h"
#include "sage/scene/Scene.h"

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>
#include <glm/gtx/norm.hpp>

namespace sage::anim {

// Ленивая инициализация одной анимированной модели: грузит ассет (или строит
// процедурный демо-щупалец при пустом Path), привязывает Animator к скелету и
// запускает клип. Ошибка загрузки помечает компонент готовым без модели —
// сущность просто не рисуется (и не пытается грузиться каждый кадр).
// Откуда взять скелет: модель, на которую показывает Mesh этой же сущности.
//
// Путь ЗДЕСЬ НЕ ХРАНИТСЯ, и это главное отличие от прежнего «Animated Model».
// Модель — принадлежность Mesh, а анимация лишь надевается на её скелет;
// поэтому смена модели в инспекторе автоматически меняет и то, что
// анимируется, а держать два поля с одним и тем же путём (и следить, чтобы они
// не разъехались) больше не нужно.
static std::string SkinnedPathOf(Scene& scene, entt::entity e) {
    const MeshRendererComponent* mr = scene.Registry().try_get<MeshRendererComponent>(e);
    if (!mr) return {};
    if (mr->Ref.type != MeshRef::Type::Model) return {};
    return mr->Ref.path;
}

// Ленивая инициализация: грузит скелетную модель по пути из Mesh, привязывает
// Animator к скелету и запускает клип. Ошибка загрузки помечает компонент
// готовым без модели — сущность просто не анимируется и не пытается грузиться
// каждый кадр.
//
// МОДЕЛИ НЕТ — НЕТ И АНИМАЦИИ. Раньше на этом месте строилось встроенное
// демо-щупальце: компонент, добавленный к объекту без модели, показывал
// шевелящийся отросток. Задумано это было как материал для примеров, а на деле
// отвечало на вопрос «почему у меня не работает анимация» самым сбивающим с
// толку способом из возможных — показывая чужую работающую анимацию вместо
// объяснения. Теперь компонент молчит, а объясняет редактор: словами и по делу.
static void BindModelClips(AnimationComponent& am) {
    am.Anim.SetRig(&am.Model->GetSkeleton(), &am.Model->Clips());
    if (am.Model->Clips().empty()) return;
    const int clip = (am.Clip >= 0 && am.Clip < am.Anim.ClipCount()) ? am.Clip : 0;
    am.Anim.Play(clip, am.Loop);
}

static bool EnsureReady(AnimationComponent& am, const std::string& path) {
    const uint64_t gen = ResourceManager::Instance().AssetsGeneration();
    if (am.Ready && am.ResolvedFrom == path && am.ResourceGen == gen) return false;

    am.Ready = true;
    am.ResolvedFrom = path;
    am.ResourceGen = gen;
    auto previous = am.Model;
    // Сначала снимаем ссылки Animator и графа на данные прежней модели и клипа.
    am.Anim.SetRig(nullptr, nullptr);
    am.Graph.Unbind();
    am.Model.reset();
    am.LayerStates.clear();
    am.LayerPoses.clear();
    am.OwnClips.clear();
    am.ClipResolvedFrom.clear();
    am.ClipSuspended = false;
    am.MissingBones = 0;

    if (!path.empty()) {
        try {
            am.Model = ResourceManager::Instance().GetSkinnedModel(path);
            if (!am.Model) throw std::runtime_error("модель не загрузилась");
        } catch (const std::exception& e) {
            LOG_ERROR("Anim") << "Не удалось подготовить анимацию по модели '" << path
                              << "': " << e.what();
        }
    }

    const bool changed = previous != am.Model;
    if (previous && changed) {
        am.MorphWeights.clear();
        am.PoseOverrides.clear();
    }
    if (am.Model) {
        BindModelClips(am);
        // Стартовые веса берём из модели, если для сущности ещё нет своих.
        if (am.MorphWeights.empty() && am.Model->MorphCount() > 0) {
            am.MorphWeights = am.Model->DefaultMorphWeights();
            am.MorphWeights.resize((size_t)am.Model->MorphCount(), 0.0f);
        }
    }
    return changed;
}

// Клип из ФАЙЛА (.sageanim) — то, чем компонент пользуется, когда клип вынут из
// модели в отдельный ассет. Кости в файле адресованы именами, здесь они
// ищутся в скелете ЭТОЙ модели: один и тот же клип играет на разных персонажах,
// и номера костей у каждого свои.
//
// Делается после EnsureReady и только при смене пути: разбор файла с тысячами
// ключей — не работа для каждого кадра.
static void EnsureClipFile(AnimationComponent& am) {
    if (!am.Model) return;
    // Выбран граф — клип не загружается и не играет, но и путь не трогаем.
    if (am.Source == AnimationComponent::SourceKind::Graph) {
        am.ClipSuspended = true;
        return;
    }
    const bool resume = am.ClipSuspended;
    am.ClipSuspended = false;
    if (am.ClipPath.empty()) {
        // Вернулись к клипам модели — снимаем свой и переподключаем аниматор.
        if (!am.ClipResolvedFrom.empty() || resume) {
            am.ClipResolvedFrom.clear();
            am.OwnClips.clear();
            am.MissingBones = 0;
            BindModelClips(am);
        }
        return;
    }
    if (!resume && am.ClipResolvedFrom == am.ClipPath) {
        if (!am.OwnClips.empty()) am.Anim.RebindClipStorage(&am.OwnClips);
        return;
    }
    am.ClipResolvedFrom = am.ClipPath;
    am.OwnClips.clear();
    am.MissingBones = 0;
    try {
        const sage::anim::ClipAsset asset =
            sage::anim::LoadClip(sage::AssetDatabase::Instance().LocatePath(am.ClipPath));
        int missing = 0;
        sage::anim::AnimationClip bound = sage::anim::Bind(asset, am.Model->GetSkeleton(), &missing);
        am.MissingBones = missing;
        if (missing > 0) {
            // Не отказ: клип от другого персонажа обычно частично подходит. Но
            // «двигается половина скелета» человек сам не объяснит.
            LOG_WARN("Anim") << "Клип '" << am.ClipPath << "': " << missing
                             << " костей не нашлось в скелете модели " << am.ResolvedFrom;
        }
        am.OwnClips.push_back(std::move(bound));
    } catch (const std::exception& e) {
        LOG_ERROR("Anim") << "Клип не прочитан '" << am.ClipPath << "': " << e.what();
        am.OwnClips.clear();
    }
    if (am.OwnClips.empty()) {
        // Файл не прочитался — оставляем модельные клипы, чтобы объект не замер
        // совсем; причина уже в логе, а редактор покажет её у слота.
        BindModelClips(am);
        return;
    }
    am.Anim.SetRig(&am.Model->GetSkeleton(), &am.OwnClips);
    am.Anim.Play(0, am.Loop);
}

// Граф анимации: файл читается при смене пути и после сохранения любого графа
// (AnimGraphRevision), привязка к скелету — при смене графа или модели.
static void EnsureGraph(AnimationComponent& am) {
    const bool wantGraph = am.Source == AnimationComponent::SourceKind::Graph;
    if (wantGraph && am.GraphInMemory) {
        am.GraphProblem.clear();   // граф подан редактором как есть
    } else if (wantGraph && !am.GraphPath.empty()) {
        const uint64_t rev = AnimGraphRevision();
        if (am.GraphResolvedFrom != am.GraphPath || am.GraphRevision != rev) {
            am.GraphResolvedFrom = am.GraphPath;
            am.GraphRevision = rev;
            am.GraphProblem.clear();
            try {
                am.GraphAsset = std::make_shared<const AnimGraph>(
                    LoadAnimGraph(sage::AssetDatabase::Instance().LocatePath(am.GraphPath)));
            } catch (const std::exception& e) {
                am.GraphProblem = std::string("Граф анимации не прочитан: ") + e.what();
                LOG_ERROR("Anim") << "Граф анимации не прочитан '" << am.GraphPath << "': " << e.what();
                am.GraphAsset = nullptr;
            }
            // Граф без подключённого выхода не даёт позы: считать его работающей
            // анимацией значило бы молча показывать позу покоя.
            if (am.GraphAsset && am.GraphProblem.empty()) {
                const int out = am.GraphAsset->OutputNode();
                if (!out || !am.GraphAsset->LinkInto(out, 0)) {
                    am.GraphProblem = out ? "Граф пуст: к узлу Output ничего не подключено"
                                          : "В графе нет узла Output";
                    LOG_WARN("Anim") << "Граф анимации '" << am.GraphPath << "': " << am.GraphProblem;
                    am.GraphAsset = nullptr;
                }
            }
        }
    } else {
        if (!am.GraphResolvedFrom.empty() || am.GraphAsset) {
            am.GraphResolvedFrom.clear();
            am.GraphAsset = nullptr;
        }
        am.GraphProblem = wantGraph ? "Граф не назначен" : std::string();
    }
    if (!am.Model || !am.GraphAsset) {
        if (am.Graph.Bound()) am.Graph.Unbind();
        return;
    }
    if (am.Graph.Graph() == am.GraphAsset.get() && am.Graph.BoundSkeleton() == &am.Model->GetSkeleton()) return;
    am.Graph.Bind(am.GraphAsset, &am.Model->GetSkeleton(), &am.Model->Clips(),
                  [](const std::string& path, ClipAsset& out, std::string& err) {
                      try {
                          out = LoadClip(sage::AssetDatabase::Instance().LocatePath(path));
                          return true;
                      } catch (const std::exception& e) {
                          err = e.what();
                          return false;
                      }
                  });
    for (const std::string& p : am.Graph.Problems()) LOG_WARN("Anim") << "Граф анимации: " << p;
    if (am.Graph.MissingBones() > 0)
        LOG_WARN("Anim") << "Граф анимации: " << am.Graph.MissingBones()
                         << " каналов клипов не нашли костей в скелете " << am.ResolvedFrom;
}

// Слои: клип и маска собираются при смене пути, маски или модели — разбор
// файла и проход по иерархии не работа для каждого кадра. Каждый кадр — только
// время и указатели (хранилище компонентов может переехать).
static void EnsureLayers(AnimationComponent& am, float dt) {
    am.LayerStates.resize(am.Layers.size());
    am.LayerPoses.clear();
    if (!am.Model || am.Layers.empty()) return;
    const Skeleton& sk = am.Model->GetSkeleton();
    for (size_t i = 0; i < am.Layers.size(); ++i) {
        const AnimationLayer& layer = am.Layers[i];
        AnimationLayerState& st = am.LayerStates[i];
        const bool rebindClip = st.BoundTo != &sk || st.ClipFrom != layer.ClipPath;
        if (rebindClip) {
            st.ClipFrom = layer.ClipPath;
            st.HasClip = false;
            st.Clip = AnimationClip{};
            st.MissingBones = 0;
            st.Time = 0.0f;
            if (!layer.ClipPath.empty()) {
                try {
                    const ClipAsset asset = LoadClip(sage::AssetDatabase::Instance().LocatePath(layer.ClipPath));
                    st.Clip = Bind(asset, sk, &st.MissingBones);
                    st.HasClip = true;
                    if (st.MissingBones > 0)
                        LOG_WARN("Anim") << "Слой '" << layer.Name << "': " << st.MissingBones
                                         << " каналов клипа без кости в скелете " << am.ResolvedFrom;
                } catch (const std::exception& e) {
                    LOG_ERROR("Anim") << "Слой '" << layer.Name << "': клип не прочитан '" << layer.ClipPath
                                      << "': " << e.what();
                }
            }
        }
        if (rebindClip || st.MaskFrom != layer.Mask) {
            st.MaskFrom = layer.Mask;
            st.JointWeights.clear();
            st.MissingMaskBones = 0;
            if (!layer.Mask.empty()) st.JointWeights = MaskWeights(sk, layer.Mask, &st.MissingMaskBones);
        }
        st.BoundTo = &sk;
        if (!st.HasClip) continue;
        // Время слоя идёт вместе с компонентом (скорость, пауза) и по кругу.
        if (am.Playing && std::isfinite(dt) && std::isfinite(am.Speed) &&
            std::isfinite(st.Clip.Duration) && st.Clip.Duration > 0.0f) {
            st.Time = static_cast<float>(std::fmod(st.Time + double(dt) * am.Speed, st.Clip.Duration));
            if (st.Time < 0.0f) st.Time += st.Clip.Duration;
        }
        AnimLayerPose pose;
        pose.Clip = &st.Clip;
        pose.Time = st.Time;
        pose.Weight = std::clamp(am.LayerWeight(i), 0.0f, 1.0f);
        pose.JointWeights = st.JointWeights.empty() ? nullptr : &st.JointWeights;
        am.LayerPoses.push_back(pose);
    }
}

// --- Обратная кинематика поверх позы ---------------------------------------
//
// IK считается ВТОРЫМ проходом: сначала аниматор кладёт позу клипа, потом по
// её глобальным матрицам решаются цели, результат уходит в тот же слой
// переопределений, и поза пересчитывается. Иначе никак: солверу нужны
// глобальные положения костей, а они и есть результат первого прохода.
//
// Решение IK хранится отдельно от ручных переопределений.
void SolveIKGoals(Scene& scene, entt::entity e, AnimationComponent& am, IKComponent& ik,
                  float dt) {
    if (!am.Model) return;
    const sage::anim::Skeleton& sk = am.Model->GetSkeleton();
    if (!ik.Enabled || ik.Goals.empty() || sk.Count() == 0 || am.Anim.BoneCount() != sk.Count()) return;

    // Мир <-> модель. Цели игра задаёт В МИРЕ (там же, где пол и предметы), а
    // солверы работают в пространстве модели — иначе они зависели бы от того,
    // куда повёрнута и как отмасштабирована сущность.
    const glm::mat4 world = scene.WorldMatrix(e) * am.Model->ImportTransform();
    const float determinant = glm::determinant(world);
    if (!std::isfinite(determinant) || determinant == 0.0f) return;
    const glm::mat4 toModel = glm::inverse(world);

    bool any = false;
    for (IKGoal& g : ik.Goals) {
        if (!g.Enabled || !std::isfinite(g.Weight) || g.Weight <= 0.0f) continue;
        if (!g.Resolved) {
            g.Resolved = true;
            g.EndJoint = g.MidJoint = g.RootJoint = -1;
            for (int i = 0; i < sk.Count(); ++i)
                if (sk.Joints[(size_t)i].Name == g.Bone) { g.EndJoint = i; break; }
            // ChainLength считается в КОСТЯХ, а солверам нужны суставы: у двух
            // костей их три (бедро-колено-ступня). Отсюда +1 — без него корень
            // и середина схлопывались бы в одну кость, и нога не гнулась.
            if (g.EndJoint >= 0 && !g.Aim) {
                const std::vector<int> chain =
                    sage::anim::ChainFromEnd(sk, g.EndJoint, std::clamp(g.ChainLength, 2, std::max(2, sk.Count() - 1)) + 1);
                if (chain.size() >= 3) {
                    g.RootJoint = chain.front();
                    g.MidJoint = chain[chain.size() - 2];
                }
            }
            if (g.EndJoint < 0) {
                LOG_WARN("Anim") << "IK: кости '" << g.Bone << "' нет в скелете — цель пропущена";
            }
        }
        if (g.EndJoint >= 0 && g.EndJoint < sk.Count()) any = true;
    }
    if (!any) return;

    std::vector<JointPose>& solvedPose = ik.SolvedPose;
    solvedPose = am.PoseOverrides;
    solvedPose.resize((size_t)sk.Count());
    const auto& rotations = am.Anim.LocalRotations();
    for (int i = 0; i < sk.Count(); ++i) {
        solvedPose[i].Rotation = rotations[i];
        solvedPose[i].HasRotation = true;
    }
    struct RestoreOverrides {
        Animator& Anim;
        const std::vector<JointPose>* Original;
        ~RestoreOverrides() { Anim.SetPoseOverride(Original); }
    } restore{am.Anim, am.Anim.PoseOverride()};

    for (IKGoal& g : ik.Goals) {
        if (!g.Enabled || !std::isfinite(g.Weight) || g.Weight <= 0.0f || g.EndJoint < 0 ||
            g.EndJoint >= sk.Count()) continue;
        const std::vector<glm::mat4>& globals = am.Anim.GlobalMatrices();

        // Прилипание к земле. Пока стопа опущена (её высота в модели ниже
        // порога), держим ту мировую точку, где она коснулась пола. Это и есть
        // лекарство от скольжения: при переносе анимации с чужого скелета длина
        // шага не совпадает с корневым движением, и без фиксации нога едет.
        glm::vec3 worldTarget = g.Target;
        if (g.Lock) {
            const glm::vec3 footModel(globals[(size_t)g.EndJoint][3]);
            const glm::vec3 footWorld(world * glm::vec4(footModel, 1.0f));
            worldTarget = sage::anim::FootLockTarget(g.Locked, g.LockedAt, g.LockBlend, dt,
                                                     footModel.y, g.PlantHeight, g.ReleaseTime,
                                                     footWorld, g.Target);
        }

        const glm::vec3 targetModel = glm::vec3(toModel * glm::vec4(worldTarget, 1.0f));

        sage::anim::IKResult res;
        if (g.Aim) {
            res = sage::anim::SolveAim(sk, globals, g.EndJoint, g.AimAxis, targetModel,
                                       g.AimMaxAngle);
        } else if (g.ChainLength <= 2 && g.MidJoint >= 0 && g.RootJoint >= 0) {
            glm::vec3 poleModel;
            const glm::vec3* pole = nullptr;
            if (g.UsePole) {
                poleModel = glm::vec3(toModel * glm::vec4(g.Pole, 1.0f));
                pole = &poleModel;
            }
            res = sage::anim::SolveTwoBone(sk, globals,
                                           {g.RootJoint, g.MidJoint, g.EndJoint},
                                           targetModel, pole);
        } else {
            const std::vector<int> chain =
                sage::anim::ChainFromEnd(sk, g.EndJoint, std::clamp(g.ChainLength, 1, std::max(1, sk.Count() - 1)) + 1);
            if (chain.size() >= 2) res = sage::anim::SolveChain(sk, globals, chain, targetModel);
        }
        if (!res.Solved) continue;
        sage::anim::ApplyIK(res, solvedPose, sk.Count(), g.Weight);

        // Пересчитываем позу, чтобы СЛЕДУЮЩАЯ цель видела уже поправленный
        // скелет: иначе две цели на одной ноге решались бы по устаревшим
        // матрицам и спорили друг с другом.
        am.Anim.SetPoseOverride(&solvedPose);
        am.Anim.RefreshPose();

        // Доворот конца (ступня по нормали склона) — после позиционирования: он
        // опирается на уже поставленную кость.
        if (!g.Aim && glm::length2(g.AlignNormal) > 1e-6f) {
            const glm::vec3 nModel =
                glm::normalize(glm::transpose(glm::mat3(world)) * g.AlignNormal);
            // Доворачиваем на РАЗНИЦУ между полом, под который анимировали
            // (ровный, нормаль +Y), и настоящим. Про оси самой кости не
            // предполагаем ничего: у реальных ригов «вверх» ступни — это и +Y,
            // и −Z, и что угодно между, так что любая догадка была бы неверна
            // ровно на половине моделей.
            const glm::quat align = glm::rotation(glm::vec3(0.0f, 1.0f, 0.0f), nModel);
            glm::mat3 basis(globals[(size_t)g.EndJoint]);
            for (int c = 0; c < 3; ++c) {
                const float len = glm::length(basis[c]);
                if (len > 1e-6f) basis[c] /= len;   // масштаб сущности не должен ехать в поворот
            }
            const glm::quat cur = glm::quat_cast(basis);
            sage::anim::IKResult rot = sage::anim::AimEnd(sk, globals, g.EndJoint,
                                                          glm::normalize(align * cur), 1.0f);
            if (rot.Solved) {
                sage::anim::ApplyIK(rot, solvedPose, sk.Count(), g.Weight);
                am.Anim.SetPoseOverride(&solvedPose);
                am.Anim.RefreshPose();
            }
        }
    }
}

void UpdateAnimators(Scene& scene, float dt) {
    auto view = scene.Registry().view<AnimationComponent>();
    for (auto e : view) {
        AnimationComponent& am = view.get<AnimationComponent>(e);
        am.Anim.SetSpeed(am.Speed);
        const bool modelChanged = EnsureReady(am, SkinnedPathOf(scene, e));
        auto* ik = scene.Registry().try_get<IKComponent>(e);
        if (ik && modelChanged) ik->ResetInstanceState();
        EnsureClipFile(am);
        EnsureGraph(am);
        if (!am.Model) continue;
        am.Anim.SetLoop(am.Loop);
        am.Anim.SetPoseOverride(am.PoseOverrides.empty() ? nullptr : &am.PoseOverrides);
        am.Anim.SetRootMotion(am.RootMotion);
        const bool graph = am.Graph.Bound();
        const bool graphSource = am.Source == AnimationComponent::SourceKind::Graph;
        // Граф выбран, но играть нечему: клип НЕ подставляется. Стоим в позе
        // покоя, причина — в am.GraphProblem (инспектор показывает её).
        if (graphSource && !graph) {
            am.Anim.SetExternalPose(nullptr);
            am.Anim.SetLayers(nullptr);
            if (am.Anim.CurrentClip() >= 0) am.Anim.Play(-1);
            am.Anim.RefreshPose();
            if (ik) SolveIKGoals(scene, e, am, *ik, dt);
            continue;
        }
        // Смена Clip в компоненте (редактор/скрипт) -> плавный кросс-фейд к нему
        // (или мгновенно, если BlendTime<=0). Anim.CurrentClip() сразу становится
        // новым, поэтому переход не перезапускается каждый кадр.
        const int want = am.Clip;
        if (!graph && am.OwnClips.empty() && want >= 0 && want < am.Anim.ClipCount() &&
            want != am.Anim.CurrentClip()) {
            if (am.BlendTime > 0.0f) am.Anim.CrossFade(want, am.BlendTime, am.Loop);
            else am.Anim.Play(want, am.Loop);
        }
        if (graph) {
            // Параметры — из общего словаря компонента: его пишут скрипты и
            // C++ (SetFloat), граф только читает.
            for (const auto& [name, value] : am.Params.Floats) am.Graph.SetFloat(name, value);
            am.Graph.Update(am.Playing ? dt * am.Speed : 0.0f,
                            am.RootMotion ? am.Anim.RootMotionJoint() : -1);
            // Указатель — каждый кадр: хранилище компонентов может переехать.
            am.Anim.SetExternalPose(&am.Graph.Pose(), am.Graph.RootDelta());
        } else {
            am.Anim.SetExternalPose(nullptr);
        }
        EnsureLayers(am, dt);
        am.Anim.SetLayers(am.LayerPoses.empty() ? nullptr : &am.LayerPoses);
        am.Anim.Update(am.Playing ? dt : 0.0f); // 0 dt: держим текущую позу

        // Корневое движение переносим на трансформ сущности. Поворотом
        // сущности — иначе персонаж, развёрнутый на 180°, шёл бы задом наперёд:
        // клип двигает его «вперёд» в СВОИХ координатах, а куда смотрит
        // сущность, знает только её трансформ.
        if (am.RootMotion) {
            const glm::vec3 delta = glm::mat3(am.Model->ImportTransform()) * am.Anim.ConsumeRootDelta();
            if (delta != glm::vec3(0.0f)) {
                Transform& tr = scene.Registry().get<Transform>(e);
                const glm::mat4 rot = sage::RotationMatrixFromEulerDegrees(tr.Rotation);
                const glm::vec3 displacement = glm::vec3(rot * glm::vec4(delta * tr.Scale, 0.0f));
                if (std::isfinite(displacement.x) && std::isfinite(displacement.y) &&
                    std::isfinite(displacement.z)) tr.Position += displacement;
            }
        }

        // IK — последним: он правит уже готовую позу и обязан видеть её целиком,
        // включая кросс-фейд и ручные переопределения.
        if (ik) SolveIKGoals(scene, e, am, *ik, dt);
    }
}

} // namespace sage::anim
