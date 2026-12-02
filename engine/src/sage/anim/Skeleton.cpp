#include "sage/anim/Skeleton.h"

#include <algorithm>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>

namespace sage::anim {

glm::mat4 Joint::LocalMatrix() const { return sage::assets::TrsMatrix(Translation, Rotation, Scale); }

Skeleton SkeletonFromData(sage::assets::SkeletonData&& data) {
    Skeleton sk;
    sk.Root = data.Root;
    sk.Joints.reserve(data.Joints.size());
    for (sage::assets::JointData& j : data.Joints) {
        Joint out;
        out.Name = std::move(j.Name);
        out.Parent = j.Parent;
        out.Translation = j.Translation;
        out.Rotation = j.Rotation;
        out.Scale = j.Scale;
        out.InverseBind = j.InverseBind;
        sk.Joints.push_back(std::move(out));
    }
    return sk;
}

AnimationClip ClipFromData(sage::assets::ClipData&& data) {
    AnimationClip clip;
    clip.Name = std::move(data.Name);
    clip.Duration = data.Duration;
    clip.Channels.reserve(data.Channels.size());
    for (sage::assets::ChannelData& c : data.Channels) {
        AnimChannel ch;
        ch.Joint = c.Joint;
        ch.Target = c.Target;
        ch.Interp = c.Interp;
        ch.Times = std::move(c.Times);
        ch.Values = std::move(c.Values);
        ch.InTangents = std::move(c.InTangents);
        ch.OutTangents = std::move(c.OutTangents);
        clip.Channels.push_back(std::move(ch));
    }
    return clip;
}

std::vector<AnimationClip> ClipsFromData(std::vector<sage::assets::ClipData>&& data) {
    std::vector<AnimationClip> out;
    out.reserve(data.size());
    for (sage::assets::ClipData& c : data) out.push_back(ClipFromData(std::move(c)));
    return out;
}

bool AnimChannel::Sample(float t, glm::vec3& outVec3, glm::quat& outQuat) const {
    if (!std::isfinite(t) || Times.empty() || Times.size() != Values.size()) return false;

    const auto right = std::upper_bound(Times.begin(), Times.end(), t);
    const size_t left = right == Times.begin() ? 0 : (size_t)(right - Times.begin() - 1);
    glm::vec4 value = Values[left];
    if (right != Times.begin() && right != Times.end() && Interp != AnimInterp::Step) {
        const float dt = Times[left + 1] - Times[left];
        if (!(dt > 0.0f) || !std::isfinite(dt)) return false;
        const float a = (t - Times[left]) / dt;
        if (Interp == AnimInterp::CubicSpline) {
            if (InTangents.size() != Values.size() || OutTangents.size() != Values.size()) return false;
            const float a2 = a * a;
            const float a3 = a2 * a;
            value = (2.0f * a3 - 3.0f * a2 + 1.0f) * value +
                    (a3 - 2.0f * a2 + a) * dt * OutTangents[left] +
                    (-2.0f * a3 + 3.0f * a2) * Values[left + 1] +
                    (a3 - a2) * dt * InTangents[left + 1];
        } else if (Target == AnimPath::Rotation) {
            const glm::vec4 next = Values[left + 1];
            const float nextLength = glm::length(next);
            const float leftLength = glm::length(value);
            if (!(nextLength > 0.0f) || !std::isfinite(nextLength) ||
                !(leftLength > 0.0f) || !std::isfinite(leftLength)) return false;
            const glm::quat aRot(value.w, value.x, value.y, value.z);
            const glm::quat bRot(next.w, next.x, next.y, next.z);
            const glm::quat rot = glm::slerp(aRot / leftLength, bRot / nextLength, a);
            value = glm::vec4(rot.x, rot.y, rot.z, rot.w);
        } else {
            value = glm::mix(value, Values[left + 1], a);
        }
    }

    if (Target == AnimPath::Rotation) {
        const float length = glm::length(value);
        if (!(length > 0.0f) || !std::isfinite(length)) return false;
        outQuat = glm::quat(value.w, value.x, value.y, value.z) / length;
    } else {
        if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) return false;
        outVec3 = glm::vec3(value);
    }
    return true;
}

static JointPose* OverrideSlot(std::vector<JointPose>& overrides, const Skeleton& sk, int joint) {
    if (joint < 0 || joint >= sk.Count()) return nullptr;
    if ((int)overrides.size() != sk.Count()) overrides.assign((size_t)sk.Count(), {});
    return &overrides[(size_t)joint];
}

void OverrideJointRotation(std::vector<JointPose>& overrides, const Skeleton& sk, int joint, const glm::quat& delta) {
    if (JointPose* p = OverrideSlot(overrides, sk, joint)) {
        p->HasRotation = true;
        p->Rotation = sk.Joints[(size_t)joint].Rotation * delta;
    }
}

void OverrideJointOffset(std::vector<JointPose>& overrides, const Skeleton& sk, int joint, const glm::vec3& offset) {
    if (JointPose* p = OverrideSlot(overrides, sk, joint)) {
        p->HasTranslation = true;
        p->Translation = sk.Joints[(size_t)joint].Translation + offset;
    }
}

} // namespace sage::anim
