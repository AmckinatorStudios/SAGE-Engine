#include "sage/anim/AnimGraph.h"

#include <algorithm>
#include <cmath>

namespace sage::anim {

namespace {
// Предел вложенности: петлю граф не пропускает (CanLink), но рекурсия по
// чужому файлу не должна зависеть только от этого.
constexpr int kMaxDepth = 64;

} // namespace

void AnimGraphInstance::Bind(std::shared_ptr<const AnimGraph> graph, const Skeleton* skeleton,
                             const std::vector<AnimationClip>* modelClips, const ClipLoader& loader) {
    // Время клипов переносится по Id узлов: правка графа в редакторе (новый
    // провод, другой вес) не должна отбрасывать анимацию в начало.
    std::unordered_map<int, float> oldTimes;
    for (const ClipState& c : m_clips) oldTimes[c.Node] = c.Time;

    m_graph = std::move(graph);
    m_skeleton = skeleton;
    m_modelClips = modelClips;
    m_ownClips.clear();
    m_clips.clear();
    m_clipOfNode.clear();
    m_blendWeights.clear();
    m_poseCache.clear();
    m_problems.clear();
    m_missingBones = 0;
    if (!m_graph || !m_skeleton) {
        m_pose = LocalPose();
        m_restPose = CachedPose();
        m_rootDelta = glm::vec3(0.0f);
        return;
    }
    SampleClipPose(*m_skeleton, nullptr, 0.0f, m_restPose.Pose);

    // Файл клипа, на который ссылаются два узла, читается и привязывается один раз.
    std::unordered_map<std::string, int> ownByPath;
    for (const AnimGraphNode& n : m_graph->Nodes) {
        if (n.Kind != AnimNodeKind::Clip) continue;
        ClipState st;
        st.Node = n.Id;
        if (auto it = oldTimes.find(n.Id); it != oldTimes.end()) st.Time = it->second;
        if (!n.ClipPath.empty()) {
            auto found = ownByPath.find(n.ClipPath);
            if (found != ownByPath.end()) {
                st.Own = found->second;
            } else {
                ClipAsset asset;
                std::string err;
                if (loader && loader(n.ClipPath, asset, err)) {
                    int missing = 0;
                    m_ownClips.push_back(sage::anim::Bind(asset, *m_skeleton, &missing));
                    m_missingBones += missing;
                    st.Own = (int)m_ownClips.size() - 1;
                    ownByPath[n.ClipPath] = st.Own;
                } else {
                    m_problems.push_back("Клип '" + n.ClipPath + "' не прочитан" +
                                         (err.empty() ? std::string() : ": " + err));
                }
            }
        } else if (!n.ClipName.empty()) {
            if (m_modelClips) {
                for (int i = 0; i < (int)m_modelClips->size(); ++i)
                    if ((*m_modelClips)[i].Name == n.ClipName) { st.Model = i; break; }
            }
            if (st.Model < 0) m_problems.push_back("В модели нет клипа '" + n.ClipName + "'");
        }
        m_clipOfNode[n.Id] = (int)m_clips.size();
        m_clips.push_back(st);
    }
    // Поза сразу, без ожидания Update: только что привязанный граф не должен
    // показывать кадр позы покоя.
    Update(0.0f);
}

void AnimGraphInstance::Unbind() {
    m_graph.reset();
    m_skeleton = nullptr;
    m_modelClips = nullptr;
    m_ownClips.clear();
    m_clips.clear();
    m_clipOfNode.clear();
    m_blendWeights.clear();
    m_poseCache.clear();
    m_problems.clear();
    m_missingBones = 0;
    m_pose = LocalPose();
    m_restPose = CachedPose();
    m_rootDelta = glm::vec3(0.0f);
}

float AnimGraphInstance::GetFloat(const std::string& name) const {
    if (auto it = m_floats.find(name); it != m_floats.end()) return it->second;
    if (m_graph)
        if (const AnimGraphParam* p = m_graph->FindParam(name)) return p->Default;
    return 0.0f;
}

const AnimationClip* AnimGraphInstance::ClipOf(const ClipState& c) const {
    if (c.Own >= 0 && c.Own < (int)m_ownClips.size()) return &m_ownClips[c.Own];
    if (c.Model >= 0 && m_modelClips && c.Model < (int)m_modelClips->size()) return &(*m_modelClips)[c.Model];
    return nullptr;
}

float AnimGraphInstance::ClipTime(int nodeId) const {
    auto it = m_clipOfNode.find(nodeId);
    return it == m_clipOfNode.end() ? 0.0f : m_clips[it->second].Time;
}

float AnimGraphInstance::BlendWeight(int nodeId) const {
    auto it = m_blendWeights.find(nodeId);
    return it == m_blendWeights.end() ? 0.0f : it->second;
}

void AnimGraphInstance::Restart() {
    for (ClipState& c : m_clips) c.Time = 0.0f;
    Update(0.0f);
}

void AnimGraphInstance::Update(float dt, int rootMotionJoint) {
    m_rootDelta = glm::vec3(0.0f);
    if (!Bound()) return;
    // Время идёт у ВСЕХ клипов, а не только у тех, чей вес сейчас не ноль:
    // иначе клип, вернувшийся в смесь, начинал бы с того кадра, где его
    // выключили, и шаги рассинхронизировались бы с весом.
    for (ClipState& c : m_clips) {
        const AnimGraphNode* n = m_graph->Find(c.Node);
        const AnimationClip* clip = ClipOf(c);
        c.RootDelta = glm::vec3(0.0f);
        if (!n || !clip) continue;
        const float from = c.Time;
        double cycles = 0.0;
        AdvanceClipTime(*clip, c.Time, double(dt) * n->Speed, n->Loop, cycles);
        if (rootMotionJoint >= 0 && std::isfinite(dt) && dt != 0.0f)
            c.RootDelta = ClipTranslationDelta(*clip, rootMotionJoint, from, c.Time, cycles);
    }
    const int out = m_graph->OutputNode();
    const AnimGraphLink* l = out ? m_graph->LinkInto(out, 0) : nullptr;
    for (auto& entry : m_poseCache) {
        entry.second.Ready = false;
        entry.second.Evaluating = false;
    }
    const CachedPose& output = l ? Eval(l->From, 0) : m_restPose;
    m_pose = output.Pose;
    m_rootDelta = output.RootDelta;
}

float AnimGraphInstance::FloatInput(const AnimGraphNode& node, int pin) const {
    const AnimGraphLink* l = m_graph->LinkInto(node.Id, pin);
    if (!l) return node.Weight;
    const AnimGraphNode* src = m_graph->Find(l->From);
    if (!src || src->Kind != AnimNodeKind::Float) return node.Weight;
    return GetFloat(src->Param);
}

const AnimGraphInstance::CachedPose& AnimGraphInstance::Eval(int nodeId, int depth) {
    const AnimGraphNode* node = m_graph->Find(nodeId);
    if (!node || depth >= kMaxDepth) return m_restPose;
    CachedPose& cached = m_poseCache[nodeId];
    if (cached.Ready) return cached;
    if (cached.Evaluating) return m_restPose;
    cached.Evaluating = true;
    cached.RootDelta = glm::vec3(0.0f);

    if (node->Kind == AnimNodeKind::Clip) {
        auto it = m_clipOfNode.find(nodeId);
        const ClipState* clip = it == m_clipOfNode.end() ? nullptr : &m_clips[it->second];
        SampleClipPose(*m_skeleton, clip ? ClipOf(*clip) : nullptr, clip ? clip->Time : 0.0f, cached.Pose);
        if (clip) cached.RootDelta = clip->RootDelta;
    } else if (node->Kind == AnimNodeKind::Blend) {
        const float input = FloatInput(*node, kBlendPinWeight);
        const float weight = std::isfinite(input) ? std::clamp(input, 0.0f, 1.0f) : 0.0f;
        m_blendWeights[nodeId] = weight;
        auto evalPin = [&](int pin) -> const CachedPose& {
            const AnimGraphLink* link = m_graph->LinkInto(nodeId, pin);
            return link ? Eval(link->From, depth + 1) : m_restPose;
        };
        if (weight <= 0.0f || weight >= 1.0f) {
            const CachedPose& chosen = evalPin(weight <= 0.0f ? kBlendPinA : kBlendPinB);
            cached.Pose = chosen.Pose;
            cached.RootDelta = chosen.RootDelta;
        } else {
            const CachedPose& a = evalPin(kBlendPinA);
            const CachedPose& b = evalPin(kBlendPinB);
            BlendPoses(a.Pose, b.Pose, weight, cached.Pose);
            cached.RootDelta = glm::mix(a.RootDelta, b.RootDelta, weight);
        }
    } else {
        cached.Pose = m_restPose.Pose;
    }
    cached.Evaluating = false;
    cached.Ready = true;
    return cached;
}

} // namespace sage::anim
