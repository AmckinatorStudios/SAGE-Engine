#include "sage/anim/Animator.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp> // glm::slerp для смешивания поворотов костей

namespace sage::anim {

int PreferredIdleClip(const std::vector<AnimationClip>& clips) {
    int best = -1;
    size_t bestExtra = 0, bestLength = 0;
    for (size_t i = 0; i < clips.size(); ++i) {
        std::string name = clips[i].Name;
        if (const size_t bar = name.find_last_of("|:"); bar != std::string::npos)
            name = name.substr(bar + 1);
        std::string lower;
        for (unsigned char c : name) lower.push_back((char)std::tolower(c));
        if (lower.find("idle") == std::string::npos) continue;
        // Слова — по разделителям и по смене регистра («CrouchIdle»).
        std::vector<std::string> words;
        std::string word;
        auto flush = [&]() { if (!word.empty()) words.push_back(word); word.clear(); };
        for (size_t k = 0; k < name.size(); ++k) {
            const unsigned char c = (unsigned char)name[k];
            if (!std::isalnum(c)) { flush(); continue; }
            if (std::isupper(c) && k > 0 && std::islower((unsigned char)name[k - 1])) flush();
            word.push_back((char)std::tolower(c));
        }
        flush();
        size_t extra = 0;
        for (const std::string& w : words)
            if (w != "idle" && w != "loop" && w != "anim" && w != "animation" && w != "loopable")
                ++extra;
        if (best < 0 || extra < bestExtra || (extra == bestExtra && lower.size() < bestLength)) {
            best = (int)i;
            bestExtra = extra;
            bestLength = lower.size();
        }
    }
    if (best >= 0) return best;
    return clips.empty() ? -1 : 0;
}

void Animator::SetRig(const Skeleton* skeleton, const std::vector<AnimationClip>* clips) {
    m_skeleton = skeleton;
    m_clips = clips;
    m_clip = -1;
    m_time = 0.0f;
    m_playing = false;
    m_fadeFromClip = -1;
    m_fadeDuration = 0.0f;
    m_fadeFromSnapshot = false;
    m_overrides = nullptr;
    m_external = nullptr;
    m_layers = nullptr;
    m_externalRootDelta = glm::vec3(0.0f);
    m_rootDelta = glm::vec3(0.0f);

    int n = skeleton ? skeleton->Count() : 0;
    m_bones.assign(n, glm::mat4(1.0f));
    m_globals.assign(n, glm::mat4(1.0f));
    m_parents.assign(n, -1);
    m_jointOrder.clear();
    m_jointOrder.reserve(n);
    m_rootJoint = -1;
    std::vector<unsigned char> state(n, 0);
    std::vector<int> path;
    for (int i = 0; i < n; ++i) {
        int joint = i;
        while (joint >= 0 && joint < n && state[joint] == 0) {
            state[joint] = 1;
            path.push_back(joint);
            joint = skeleton->Joints[joint].Parent;
        }
        while (!path.empty()) {
            const int child = path.back();
            path.pop_back();
            const int parent = skeleton->Joints[child].Parent;
            // Родитель должен быть уже обработан. Битая ссылка или цикл
            // обрываются на первой кости цепочки.
            if (parent >= 0 && parent < n && state[parent] == 2)
                m_parents[child] = parent;
            state[child] = 2;
            m_jointOrder.push_back(child);
        }
        if (m_rootJoint < 0 && skeleton->Joints[i].Parent == -1) m_rootJoint = i;
    }
    if (m_rootJoint < 0 && n > 0) m_rootJoint = m_jointOrder.front();

    if (!skeleton) m_pose.Resize(0);

    // Начальная поза — дефолтная (bind): палитра из TRS дефолтов.
    ComputePoseBlended(1.0f);
}

void Animator::Play(int clipIndex, bool loop) {
    m_fadeFromClip = -1; // мгновенное переключение отменяет активный кросс-фейд
    m_fadeDuration = 0.0f;
    m_fadeFromSnapshot = false;
    m_externalRootDelta = glm::vec3(0.0f);
    m_rootDelta = glm::vec3(0.0f);
    if (!m_clips || clipIndex < 0 || clipIndex >= (int)m_clips->size()) {
        m_playing = false;
        m_clip = -1;
        m_time = 0.0f;
        return;
    }
    m_clip = clipIndex;
    const float duration = (*m_clips)[clipIndex].Duration;
    m_time = !loop && m_speed < 0.0f && std::isfinite(duration) ? std::max(duration, 0.0f) : 0.0f;
    m_loop = loop;
    m_playing = true;
}

bool Animator::Play(const std::string& clipName, bool loop) {
    if (!m_clips) return false;
    for (int i = 0; i < (int)m_clips->size(); ++i) {
        if ((*m_clips)[i].Name == clipName) { Play(i, loop); return true; }
    }
    return false;
}

void Animator::CrossFade(int clipIndex, float fadeDuration, bool loop) {
    if (!m_clips || clipIndex < 0 || clipIndex >= (int)m_clips->size()) return;
    // Нечего смешивать (ничего не играет) или нулевой переход — обычный Play.
    if (m_clip < 0 || !std::isfinite(fadeDuration) || fadeDuration <= 0.0f) { Play(clipIndex, loop); return; }
    if (clipIndex == m_clip && m_playing) {
        m_loop = loop;
        return;
    }

    if (Fading() && m_skeleton) {
        SamplePose(m_clip, m_time, m_interruptedPose);
        if (!m_fadeFromSnapshot) SamplePose(m_fadeFromClip, m_fadeFromTime, m_fadePose);
        BlendPoses(m_fadePose, m_interruptedPose, FadeWeight(), m_interruptedPose);
        std::swap(m_fadePose, m_interruptedPose);
        m_fadeFromSnapshot = true;
    } else {
        m_fadeFromSnapshot = false;
    }

    m_fadeFromClip = m_clip;    // текущий становится затухающим
    m_fadeFromTime = m_time;
    m_fadeFromLoop = m_loop;
    m_fadeElapsed = 0.0f;
    m_fadeDuration = fadeDuration;

    m_clip = clipIndex;         // новый — проявляющийся
    const float duration = (*m_clips)[clipIndex].Duration;
    m_time = !loop && m_speed < 0.0f && std::isfinite(duration) ? std::max(duration, 0.0f) : 0.0f;
    m_loop = loop;
    m_playing = true;
}

bool Animator::CrossFade(const std::string& clipName, float fadeDuration, bool loop) {
    if (!m_clips) return false;
    for (int i = 0; i < (int)m_clips->size(); ++i) {
        if ((*m_clips)[i].Name == clipName) { CrossFade(i, fadeDuration, loop); return true; }
    }
    return false;
}

float Animator::FadeWeight() const {
    if (m_fadeFromClip < 0 || m_fadeDuration <= 0.0f) return 1.0f;
    float w = m_fadeElapsed / m_fadeDuration;
    return w < 0.0f ? 0.0f : (w > 1.0f ? 1.0f : w);
}

const std::string& Animator::ClipName(int i) const {
    static const std::string kEmpty;
    if (!m_clips || i < 0 || i >= (int)m_clips->size()) return kEmpty;
    return (*m_clips)[i].Name;
}

// Продвигает время клипа с учётом лупа/окончания. Возвращает false, если
// НЕзацикленный клип доиграл (вызывающий останавливает).
bool AdvanceClipTime(const AnimationClip& clip, float& time, double step, bool loop, double& cycles) {
    cycles = 0.0;
    const double duration = clip.Duration;
    if (!(duration > 0.0) || !std::isfinite(duration)) {
        time = 0.0f;
        return loop;
    }
    const double next = time + (std::isfinite(step) ? step : 0.0);
    if (loop) {
        double phase = std::fmod(next, duration);
        cycles = std::floor(next / duration);
        if (phase < 0.0) phase += duration;
        time = static_cast<float>(phase);
        return true;
    }
    time = static_cast<float>(std::clamp(next, 0.0, duration));
    return step < 0.0 ? next > 0.0 : next < duration;
}

void Animator::Seek(float time) {
    if (!m_skeleton || !std::isfinite(time)) return;
    m_externalRootDelta = glm::vec3(0.0f);
    m_rootDelta = glm::vec3(0.0f);
    // Кросс-фейд — это состояние ПЕРЕХОДА, накопленное во времени; при явной
    // перемотке его нечем восстановить, поэтому переход схлопывается в целевой
    // клип (он и так был бы результатом через долю секунды).
    m_fadeFromClip = -1;
    m_fadeDuration = 0.0f;
    m_fadeElapsed = 0.0f;

    if (m_clips && m_clip >= 0 && m_clip < (int)m_clips->size()) {
        float duration = (*m_clips)[m_clip].Duration;
        if (duration > 0.0f && std::isfinite(duration)) {
            if (m_loop) {
                time = std::fmod(time, duration);
                if (time < 0.0f) time += duration;
            } else {
                time = time < 0.0f ? 0.0f : (time > duration ? duration : time);
            }
        } else {
            time = 0.0f;
        }
    }
    m_time = time;
    ComputePoseBlended(1.0f);
}

void Animator::SetRootMotion(bool enabled) {
    if (m_rootMotion == enabled) return;
    m_rootMotion = enabled;
    m_externalRootDelta = glm::vec3(0.0f);
    m_rootDelta = glm::vec3(0.0f);
}

glm::vec3 ClipTranslationDelta(const AnimationClip& clip, int joint, float from, float to, double cycles) {
    if (from == to && cycles == 0.0) return glm::vec3(0.0f);
    for (const AnimChannel& channel : clip.Channels) {
        if (channel.Joint != joint || channel.Target != AnimPath::Translation) continue;
        glm::vec3 start, end;
        glm::quat unused;
        if (!channel.Sample(from, start, unused) || !channel.Sample(to, end, unused)) break;
        glm::dvec3 delta = glm::dvec3(end) - glm::dvec3(start);
        if (cycles != 0.0 && channel.Sample(0.0f, start, unused) &&
            channel.Sample(clip.Duration, end, unused))
            delta += cycles * (glm::dvec3(end) - glm::dvec3(start));
        return glm::vec3(delta);
    }
    return glm::vec3(0.0f);
}

void Animator::Update(float dt) {
    if (!m_skeleton) return;
    const double step = std::isfinite(dt) && std::isfinite(m_speed) ? double(dt) * m_speed : 0.0;
    const size_t joints = m_skeleton->Joints.size();
    const bool external = m_external && m_external->T.size() == joints &&
                          m_external->R.size() == joints && m_external->S.size() == joints;
    const bool extractClipMotion = m_rootMotion && !external && m_rootJoint >= 0;
    const float previousWeight = FadeWeight();
    glm::vec3 motion(0.0f), outgoingMotion(0.0f);
    if (!external && step != 0.0 && m_clips) {
        if (m_playing && m_clip >= 0 && m_clip < ClipCount()) {
            const float from = m_time;
            double cycles = 0.0;
            m_playing = AdvanceClipTime((*m_clips)[m_clip], m_time, step, m_loop, cycles);
            if (extractClipMotion) motion = ClipTranslationDelta((*m_clips)[m_clip], m_rootJoint, from, m_time, cycles);
        }
        if (Fading()) {
            if (!m_fadeFromSnapshot && m_fadeFromClip < ClipCount()) {
                const float from = m_fadeFromTime;
                double cycles = 0.0;
                AdvanceClipTime((*m_clips)[m_fadeFromClip], m_fadeFromTime, step, m_fadeFromLoop, cycles);
                if (extractClipMotion)
                    outgoingMotion = ClipTranslationDelta((*m_clips)[m_fadeFromClip], m_rootJoint,
                                                          from, m_fadeFromTime, cycles);
            }
            // Если кадр пересёк конец перехода, его остаток целиком от нового клипа.
            const double fadeStep = std::min(std::abs(step), double(m_fadeDuration - m_fadeElapsed));
            m_fadeElapsed += static_cast<float>(fadeStep);
            const float weight = FadeWeight();
            const float frameWeight = 1.0f - (1.0f - (previousWeight + weight) * 0.5f) *
                                                    static_cast<float>(fadeStep / std::abs(step));
            motion = glm::mix(outgoingMotion, motion, frameWeight);
            if (weight >= 1.0f) m_fadeFromClip = -1;
        }
    }
    if (m_rootMotion && m_rootJoint >= 0) {
        const glm::vec3 localDelta = external ? m_externalRootDelta : motion;
        const glm::vec3 delta = glm::mat3(m_skeleton->Root) * localDelta;
        if (std::isfinite(delta.x) && std::isfinite(delta.y) && std::isfinite(delta.z))
            m_rootDelta += delta;
    }
    m_externalRootDelta = glm::vec3(0.0f);
    ComputePoseBlended(FadeWeight());
}

void SampleClipPose(const Skeleton& skeleton, const AnimationClip* clip, float time, LocalPose& out) {
    const auto& joints = skeleton.Joints;
    const int n = (int)joints.size();
    out.Resize(n);
    for (int i = 0; i < n; ++i) {
        out.T[i] = joints[i].Translation;
        out.R[i] = joints[i].Rotation;
        out.S[i] = joints[i].Scale;
    }
    if (!clip) return;
    for (const AnimChannel& ch : clip->Channels) {
        if (ch.Joint < 0 || ch.Joint >= n) continue;
        glm::vec3 v; glm::quat q;
        if (!ch.Sample(time, v, q)) continue;
        switch (ch.Target) {
            case AnimPath::Translation: out.T[ch.Joint] = v; break;
            case AnimPath::Rotation:    out.R[ch.Joint] = q; break;
            case AnimPath::Scale:       out.S[ch.Joint] = v; break;
        }
    }
}

void BlendPoses(const LocalPose& a, const LocalPose& b, float w, LocalPose& out) {
    const int n = std::min(a.Size(), b.Size());
    // out может совпадать с a или с b: значения покостно читаются до записи.
    if (&out != &a && &out != &b) out = a;
    for (int i = 0; i < n; ++i) {
        out.T[i] = glm::mix(a.T[i], b.T[i], w);
        out.S[i] = glm::mix(a.S[i], b.S[i], w);
        out.R[i] = glm::slerp(a.R[i], b.R[i], w);
    }
}

void ApplyLayer(const AnimLayerPose& layer, LocalPose& pose) {
    if (!layer.Clip || !std::isfinite(layer.Weight) || layer.Weight <= 0.0f) return;
    const int n = pose.Size();
    const float base = std::min(layer.Weight, 1.0f);
    for (const AnimChannel& ch : layer.Clip->Channels) {
        if (ch.Joint < 0 || ch.Joint >= n) continue;
        float w = base;
        if (layer.JointWeights) w *= (ch.Joint < (int)layer.JointWeights->size()) ? (*layer.JointWeights)[ch.Joint] : 0.0f;
        if (!std::isfinite(w) || w <= 0.0f) continue;
        glm::vec3 v; glm::quat q;
        if (!ch.Sample(layer.Time, v, q)) continue;
        switch (ch.Target) {
            case AnimPath::Translation: pose.T[ch.Joint] = glm::mix(pose.T[ch.Joint], v, w); break;
            case AnimPath::Rotation:    pose.R[ch.Joint] = glm::slerp(pose.R[ch.Joint], q, w); break;
            case AnimPath::Scale:       pose.S[ch.Joint] = glm::mix(pose.S[ch.Joint], v, w); break;
        }
    }
}

std::vector<float> MaskWeights(const Skeleton& skeleton, const std::vector<std::string>& bones, int* missing) {
    const int n = skeleton.Count();
    std::vector<char> picked((size_t)n, 0);
    int lost = 0;
    for (const std::string& name : bones) {
        int found = -1;
        for (int i = 0; i < n; ++i)
            if (skeleton.Joints[(size_t)i].Name == name) { found = i; break; }
        if (found < 0) ++lost;
        else picked[(size_t)found] = 1;
    }
    if (missing) *missing = lost;
    // Кость в маске, если выбрана она сама или любой её предок: маску задают
    // «от плеча», и пальцы руки обязаны идти вместе с ней.
    std::vector<float> out((size_t)n, 0.0f);
    for (int i = 0; i < n; ++i) {
        for (int j = i, depth = 0; j >= 0 && j < n && depth < n;
             j = skeleton.Joints[(size_t)j].Parent, ++depth) {
            if (picked[(size_t)j]) { out[(size_t)i] = 1.0f; break; }
        }
    }
    return out;
}

void Animator::SamplePose(int clipIndex, float time, LocalPose& out) const {
    const AnimationClip* clip =
        (clipIndex >= 0 && m_clips && clipIndex < (int)m_clips->size()) ? &(*m_clips)[clipIndex] : nullptr;
    SampleClipPose(*m_skeleton, clip, time, out);
}

void Animator::ComputePoseBlended(float weight) {
    if (!m_skeleton) return;
    const auto& joints = m_skeleton->Joints;
    int n = (int)joints.size();

    // 1. Локальные TRS активного клипа; при кросс-фейде — смешать с затухающим
    //    (weight: 0 -> целиком старый, 1 -> целиком новый). Позы смешиваются В
    //    ПРОСТРАНСТВЕ TRS (lerp T/S, slerp R), а не матриц — так суставы идут по
    //    кратчайшей дуге без «схлопывания» масштаба.
    LocalPose& pose = m_pose;
    if (m_external && m_external->Size() == n && m_external->R.size() == (size_t)n &&
        m_external->S.size() == (size_t)n) {
        // Позу построил граф анимации — клипы аниматора не участвуют.
        pose = *m_external;
    } else {
        SamplePose(m_clip, m_time, pose);
        if (m_fadeFromClip >= 0 && weight < 1.0f) {
            if (!m_fadeFromSnapshot) SamplePose(m_fadeFromClip, m_fadeFromTime, m_fadePose);
            BlendPoses(m_fadePose, pose, weight, pose);
        }
    }
    // Слои — поверх основной позы (клипа или графа) и ДО ручных
    // переопределений: правка кости в редакторе и IK выигрывают и у слоя.
    if (m_layers)
        for (const AnimLayerPose& layer : *m_layers) ApplyLayer(layer, pose);
    std::vector<glm::vec3>& t = pose.T;
    std::vector<glm::quat>& r = pose.R;
    std::vector<glm::vec3>& s = pose.S;

    if (m_rootMotion && m_rootJoint >= 0)
        t[m_rootJoint] = joints[m_rootJoint].Translation;

    // 2. Переопределения позы поверх клипа — то, что аниматор поставил руками.
    //    Именно ЗДЕСЬ, после смешивания: правка кости должна выигрывать у клипа
    //    и во время кросс-фейда тоже, иначе поставленная поза «плавала» бы вслед
    //    за переходом. Вектор короче скелета — это норма: кости, до которых
    //    аниматор не дошёл, остаются от клипа.
    if (m_overrides) {
        const int count = std::min(n, (int)m_overrides->size());
        for (int i = 0; i < count; ++i) {
            const JointPose& o = (*m_overrides)[i];
            if (o.HasTranslation) t[i] = o.Translation;
            if (o.HasRotation) r[i] = o.Rotation;
            if (o.HasScale) s[i] = o.Scale;
        }
    }

    // 3. Локальные матрицы из TRS.
    std::vector<glm::mat4>& local = m_local;
    local.resize((size_t)n);
    for (int i = 0; i < n; ++i) {
        local[i] = glm::translate(glm::mat4(1.0f), t[i]) * glm::mat4_cast(r[i]) *
                   glm::scale(glm::mat4(1.0f), s[i]);
    }

    // Родители уже рассчитаны в порядке, собранном при привязке скелета.
    for (int i : m_jointOrder) {
        const int p = m_parents[i];
        m_globals[i] = (p >= 0 ? m_globals[p] : m_skeleton->Root) * local[i];
    }

    // 5. Палитра костей: global * inverseBind.
    for (int i = 0; i < n; ++i) {
        m_bones[i] = m_globals[i] * joints[i].InverseBind;
    }
}

} // namespace sage::anim
