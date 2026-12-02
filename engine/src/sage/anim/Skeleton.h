#pragma once
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "sage/assets/SkeletonData.h"

// ---------------------------------------------------------------------------
// Скелет и анимационные клипы — данные скелетной анимации, независимые от GPU
// и графического API (как sage/physics независим от бэкенда физики). Загружаются
// из glTF (см. SkinnedModel) или строятся процедурно; проигрываются классом
// Animator, который выдаёт палитру матриц костей для скиннинг-шейдера.
// ---------------------------------------------------------------------------
namespace sage::anim {

// Максимум костей в палитре; из него строится высота текстуры палитры
// (4 текселя RGBA32F на кость) во всех скиннинг-шейдерах (основной, теневой,
// контурный). Палитра в текстуре, а не в uniform mat4[]: 256 матриц — это 1024
// vec4, весь лимит вершинной стадии NVIDIA, и программа не линковалась (C6020).
// Персонажи с 150-200 костями (лицо, пальцы) в 128 не помещались, и вершины на
// «лишних» костях теряли влияние.
constexpr int kMaxBones = sage::assets::kMaxSkinJoints;

// Кость (сустав) скелета. Локальный дефолт хранится как TRS, чтобы каналы
// анимации могли независимо переопределять перенос/поворот/масштаб, а поворот
// корректно интерполировался сферически (slerp).
struct Joint {
    std::string Name;
    int Parent = -1;                       // индекс родителя в Skeleton::Joints (-1 — корень)
    glm::vec3 Translation{0.0f};
    glm::quat Rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 Scale{1.0f};
    glm::mat4 InverseBind{1.0f};           // mesh-space -> joint-space (из glTF inverseBindMatrices)

    glm::mat4 LocalMatrix() const;         // TRS дефолтной позы
};

struct Skeleton {
    std::vector<Joint> Joints;

    // Трансформ НАД корневой костью: всё, что стоит в файле выше скелета.
    //
    // ЗАЧЕМ. В glTF обратные bind-матрицы (InverseBind) заданы относительно
    // КОРНЯ СЦЕНЫ, а не корня скелета, и глобальная матрица кости по спецификации
    // тоже считается от корня сцены. Экспортёры почти всегда кладут над скелетом
    // пару узлов с поворотом (смена Z-up на Y-up у 3D-редактора, корневая обёртка у
    // выгрузок оттуда). Пока эта цепочка отбрасывалась, каждая кость получала
    // множитель Root^-1 — модель целиком оказывалась повёрнутой (обычно на 180°
    // вокруг Y, то есть спиной к камере), и жёстко привязанные к костям детали
    // сходились с ней только потому, что ошибка была общей.
    //
    // Матрицей, а не TRS: над скелетом встречается зеркальный масштаб (-1 по
    // оси), а разложение такой матрицы в TRS неоднозначно. Анимация её не
    // трогает — она общая для всего скелета и в клипах не участвует.
    glm::mat4 Root{1.0f};

    int Count() const { return (int)Joints.size(); }
};

// Что анимирует канал у одной кости.
using AnimPath = sage::assets::AnimPath;
// Как интерполировать между ключами.
//
// КУБИЧЕСКАЯ — ОТДЕЛЬНЫМ ВИДОМ, а не «как линейная». Формат её даёт (glTF
// CUBICSPLINE, экспорт 3D-редактор с кривыми Безье), и кривая там задана не только
// значениями, но и КАСАТЕЛЬНЫМИ на входе и выходе ключа. Пока её сводили к
// линейной, значения ключей читались не с того места: у CUBICSPLINE выход
// сэмплера — тройка «касательная на входе, значение, касательная на выходе»,
// и разбор брал первую из трёх. То есть поза бралась из касательной — числа,
// которое к позе отношения не имеет. Снаружи это и есть «анимация дёргается».
// Перечисления — общие с данными импорта (sage/assets/SkeletonData.h).
using AnimInterp = sage::assets::AnimInterp;

// Один канал: последовательность ключей (время → значение) для одного свойства
// одной кости. Для Translation/Scale значимы xyz Values; для Rotation — кватернион
// (x,y,z,w) в Values.
struct AnimChannel {
    int Joint = -1;
    AnimPath Target = AnimPath::Translation;
    AnimInterp Interp = AnimInterp::Linear;
    std::vector<float> Times;      // возрастающие метки времени (сек)
    std::vector<glm::vec4> Values; // по одному значению на метку
    // Касательные кубической кривой — по одной паре на ключ. Заполняются ТОЛЬКО
    // при Interp == CubicSpline; у прочих видов пусты, и места не занимают.
    std::vector<glm::vec4> InTangents;
    std::vector<glm::vec4> OutTangents;

    // Сэмплирует канал в момент t: перенос/масштаб — в outVec3, поворот — в outQuat.
    // Возвращает false для некорректных данных, оставляя выходы без изменений.
    bool Sample(float t, glm::vec3& outVec3, glm::quat& outQuat) const;
};

// Переопределение локальной позы ОДНОЙ кости — то, чем инструмент анимации
// правит позу поверх клипа (или вместо него, когда клипа нет).
//
// Переопределения хранятся в тех же локальных TRS, что и ключи клипа, и
// применяются ПОСЛЕ сэмплирования и смешивания клипов. Поэтому они складываются
// с клипом предсказуемо: переопределённое свойство берётся отсюда, остальные —
// из клипа. Флаги раздельные по T/R/S: анимировать поворот руки, оставив
// перенос от клипа, — обычная задача, и она не должна требовать ключей на всё.
struct JointPose {
    bool HasTranslation = false;
    bool HasRotation = false;
    bool HasScale = false;
    glm::vec3 Translation{0.0f};
    glm::quat Rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 Scale{1.0f};

    bool Any() const { return HasTranslation || HasRotation || HasScale; }
    void Clear() { HasTranslation = HasRotation = HasScale = false; }
};

// Анимационный клип: набор каналов + длительность (макс. время ключей).
struct AnimationClip {
    std::string Name;
    float Duration = 0.0f;
    std::vector<AnimChannel> Channels;
};

// Скелет и клипы из данных импорта (sage/assets/SkeletonData.h). Импорт и кэш
// моделей готовят только данные; во что они превращаются здесь — решает
// анимация. Rvalue: массивы ключей переезжают, а не копируются.
Skeleton SkeletonFromData(sage::assets::SkeletonData&& data);
AnimationClip ClipFromData(sage::assets::ClipData&& data);
std::vector<AnimationClip> ClipsFromData(std::vector<sage::assets::ClipData>&& data);

// Ручная поза поверх позы покоя (SetJointRotation / SetJointOffset скриптов).
// И поворот, и сдвиг ДОБАВЛЯЮТСЯ к тому, как кость стоит в файле: «отклонить
// плечо на 30°», «опустить голову на пиксель» читаются одинаково на любой
// модели, а абсолютные значения стёрли бы её собственную расстановку костей.
// overrides растягивается до числа костей; неверный номер кости — ничего.
void OverrideJointRotation(std::vector<JointPose>& overrides, const Skeleton& sk, int joint, const glm::quat& delta);
void OverrideJointOffset(std::vector<JointPose>& overrides, const Skeleton& sk, int joint, const glm::vec3& offset);

} // namespace sage::anim
