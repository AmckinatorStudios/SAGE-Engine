#pragma once
#include "sage/render/LightCookies.h"
#include "sage/scene/Light.h"
#include "sage/render/ShadowMap.h"
#include "Shader.h"
#include <glm/glm.hpp>
#include <algorithm>
#include <string>

inline void UploadLightingView(Shader& shader, const glm::mat4& view, const glm::mat4& proj,
                               const glm::vec3& viewPos) {
    shader.SetVec3("uViewPos", viewPos);
    // Строка Z матрицы взгляда направлена от сцены к камере.
    const glm::vec3 orthoToViewer = proj[3][3] == 1.0f
        ? glm::normalize(glm::vec3(view[0][2], view[1][2], view[2][2]))
        : glm::vec3(0.0f);
    shader.SetVec3("uOrthoToViewer", orthoToViewer);
}

// Заливает в шейдер все uniform'ы, описывающие освещение сцены: фоновую
// засветку, солнце и точечные источники. Любые шейдеры-приёмники, ожидающие
// одинаковый набор имён uniform'ов (uAmbient*, uSun*, uPointLights[]),
// используют один и тот же вызов — не нужно дублировать имена на каждый шейдер.
inline void UploadLighting(Shader& shader, const LightingEnvironment& env) {
    // Ambient берётся из скайбокса, если он включён (см. ResolveAmbient) —
    // освещение согласовано с видимым небом.
    glm::vec3 ambientSky, ambientGround;
    env.ResolveAmbient(ambientSky, ambientGround);
    shader.SetVec3("uAmbientSky", ambientSky);
    shader.SetVec3("uAmbientGround", ambientGround);
    shader.SetFloat("uAmbientStrength", env.AmbientStrength);

    // Кластерный список включает тот, кто его построил для своего вида
    // (render/LightClusters.h); по умолчанию — массивы ниже. Юнит сэмплера
    // ставится всегда: иначе он остался бы на нулевом, вместе с albedo.
    shader.SetInt("uClustered", 0);
    shader.SetInt("uLightGrid", 7);   // sage::render::kLightClusterUnit
    sage::render::LightCookies::Current().Upload(shader);

    shader.SetVec3("uSunDir", env.Sun.Direction);
    shader.SetVec3("uSunColor", env.Sun.Color);
    shader.SetFloat("uSunIntensity", env.Sun.Intensity);

    int count = std::min(static_cast<int>(env.PointLights.size()), LightingEnvironment::MaxPointLights);
    shader.SetInt("uNumPointLights", count);
    for (int i = 0; i < count; ++i) {
        const PointLight& light = env.PointLights[i];
        std::string prefix = "uPointLights[" + std::to_string(i) + "].";
        shader.SetVec3(prefix + "position", light.Position);
        shader.SetVec3(prefix + "color", light.Color);
        shader.SetFloat(prefix + "intensity", light.Intensity);
        shader.SetFloat(prefix + "constant", light.Constant());
        shader.SetFloat(prefix + "linear", light.Linear());
        shader.SetFloat(prefix + "quadratic", light.Quadratic());
        // Место в атласе теней. Раздаётся покадрово (см. LocalShadowAtlas::
        // Prepare); -1 означает «тени у этого источника в этом кадре нет».
        shader.SetInt(prefix + "shadowSlot", light.ShadowSlot);
        shader.SetInt(prefix + "cookie", sage::render::LightCookies::Current().SlotOf(light.Cookie));
        shader.SetVec3(prefix + "forward", light.Forward);
        shader.SetVec3(prefix + "right", light.Right);
    }

    // Прожекторы (spot): то же затухание, плюс направление конуса и косинусы
    // внутреннего/внешнего угла для мягкого края (см. lit.frag CalcSpotLight).
    int spotCount = std::min(static_cast<int>(env.SpotLights.size()), LightingEnvironment::MaxSpotLights);
    shader.SetInt("uNumSpotLights", spotCount);
    for (int i = 0; i < spotCount; ++i) {
        const SpotLight& light = env.SpotLights[i];
        std::string prefix = "uSpotLights[" + std::to_string(i) + "].";
        shader.SetVec3(prefix + "position", light.Position);
        shader.SetVec3(prefix + "direction", light.Direction);
        shader.SetVec3(prefix + "color", light.Color);
        shader.SetFloat(prefix + "intensity", light.Intensity);
        shader.SetFloat(prefix + "constant", light.Constant());
        shader.SetFloat(prefix + "linear", light.Linear());
        shader.SetFloat(prefix + "quadratic", light.Quadratic());
        shader.SetFloat(prefix + "cosInner", light.CosInner());
        shader.SetFloat(prefix + "cosOuter", light.CosOuter());
        shader.SetInt(prefix + "shadowSlot", light.ShadowSlot);
        shader.SetInt(prefix + "cookie", sage::render::LightCookies::Current().SlotOf(light.Cookie));
        shader.SetVec3(prefix + "right", light.Right);
    }

    // Туман (атмосфера сцены) — применяется только в режиме полного освещения.
    shader.SetInt("uFogEnabled", env.Fog.Enabled ? 1 : 0);
    shader.SetVec3("uFogColor", env.Fog.Color);
    shader.SetFloat("uFogStart", env.Fog.Start);
    shader.SetFloat("uFogEnd", env.Fog.End);
    shader.SetInt("uFogMode", env.Fog.Kind == FogSettings::Mode::ExponentialHeight ? 1 : 0);
    shader.SetFloat("uFogDensity", std::max(env.Fog.Density, 0.0f));
    shader.SetFloat("uFogFalloff", std::max(env.Fog.HeightFalloff, 0.0f));
    shader.SetFloat("uFogHeight", env.Fog.BaseHeight);
    shader.SetFloat("uFogMaxOpacity", std::clamp(env.Fog.MaxOpacity, 0.0f, 1.0f));
    shader.SetFloat("uFogSunScatter", std::max(env.Fog.SunScatter, 0.0f));
    shader.SetFloat("uFogSunExponent", std::max(env.Fog.SunExponent, 1.0f));
}

// Тени прожекторов и точечных источников: один атлас (см. render/ShadowAtlas.h).
// Только раскладка плиток — плитку и проекцию своего места шейдер считает сам,
// поэтому массивов по местам (и потолка числа теневых ламп) здесь нет.
inline void UploadLocalShadowUniforms(Shader& shader, const sage::render::LocalShadowBinding& local) {
    shader.SetInt("uLocalShadowAtlas", sage::render::kLocalShadowUnit);
    shader.SetInt("uLocalShadowsEnabled", local.Enabled ? 1 : 0);
    shader.SetFloat("uLocalAtlasTexel", local.AtlasTexel);
    shader.SetInt("uLocalAtlasGrid", local.Grid);
    shader.SetFloat("uLocalTileUV", local.TileUV);
    shader.SetFloat("uLocalTileTexels", (float)local.TileTexels);
    shader.SetInt("uLocalSpotCount", local.SpotCount);
}

// Заливает uniform'ы карт теней в шейдер-приёмник: матрицы пространства света
// по каскадам, номера текстурных юнитов и флаг включённости. Тень применяется
// только к вкладу солнца (см. PbrShader.h). Вызывается после UploadLighting
// для тех же шейдеров.
//
// Одна карта — частный случай каскадов с Count == 1: шейдер найдёт фрагмент в
// нулевом каскаде и дальше не пойдёт. Поэтому отдельного «некаскадного» пути
// здесь нет и разойтись двум путям негде.
inline void UploadShadowUniforms(Shader& shader, const ShadowBinding& shadows) {
    const int count = std::max(1, std::min(shadows.Count, ShadowMap::kMaxCascades));
    // Имена — готовые строки: заливка идёт на каждый шейдер каждого прохода, и
    // собирать их конкатенацией значило бы десяток выделений памяти на вызов.
    static const std::string kMatrix[] = {"uShadowLightSpace[0]", "uShadowLightSpace[1]",
                                          "uShadowLightSpace[2]"};
    static const std::string kParams[] = {"uShadowCascade[0]", "uShadowCascade[1]",
                                          "uShadowCascade[2]"};
    static const std::string kMap[] = {"uShadowMap", "uShadowMap1", "uShadowMap2"};
    static_assert(ShadowMap::kMaxCascades == 3, "таблицы имён выше — по числу каскадов");
    for (int i = 0; i < ShadowMap::kMaxCascades; ++i) {
        const int src = std::min(i, count - 1);
        shader.SetMat4(kMatrix[i], shadows.Matrices[src]);
        // Параметры каскада одним vec4 (см. uShadowCascade в PbrShaderLighting.h).
        shader.SetVec4(kParams[i], glm::vec4(shadows.TexelWorld[src], shadows.DepthPerTexel[src],
                                             shadows.PenumbraTexels[src], shadows.SearchTexels[src]));
        shader.SetInt(kMap[i], ShadowCascadeUnit(i));
    }
    shader.SetInt("uShadowCascades", count);
    shader.SetInt("uShadowsEnabled", shadows.Enabled ? 1 : 0);
    shader.SetFloat("uShadowFadeStart", shadows.FadeStart);
    shader.SetFloat("uShadowFadeEnd", shadows.FadeEnd);
    UploadLocalShadowUniforms(shader, shadows.Local);
}

// Привязать карты и залить uniform'ы одним вызовом. Разделять эти два шага —
// значит завести место, где можно сделать один и забыть другой; результат
// (шейдер сэмплирует чужую текстуру) выглядит как случайные чёрные пятна и
// ищется долго.
inline void BindAndUploadShadows(Shader& shader, const ShadowBinding& shadows) {
    shadows.Bind();
    UploadShadowUniforms(shader, shadows);
}
