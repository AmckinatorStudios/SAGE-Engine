#pragma once
#include <array>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>
#include "sage/assets/MeshData.h"

namespace sage::assets {
// Bounded, scene-owned CPU data. No GPU objects or shared mutable cache.
struct TerrainData {
    enum class Brush { Raise, Lower, Smooth, Flatten, Paint };
    static constexpr int MaxResolution = 128;
    bool Enabled = true, Collision = true, Flat = true, Editing = false;
    float Size = 32.0f;
    int Resolution = 32;
    std::vector<float> Heights;
    std::vector<unsigned char> Paint;
    // The second face inherits Paint for legacy scenes. Mode never changes stored colors.
    std::vector<unsigned char> PaintSecond;
    bool TrianglePaint = false;
    std::array<glm::vec3, 4> Colors{{{.24f,.48f,.16f},{.72f,.63f,.40f},{.38f,.38f,.40f},{.85f,.87f,.88f}}};
    Brush Tool = Brush::Raise;
    float Radius = 3.0f, Strength = 2.0f, Level = 0.0f;
    int Surface = 0;
    void Validate();
    void Resize(int resolution);
    bool Apply(glm::vec2 center, float amount);
    float HeightAt(glm::vec2 point) const;
    MeshData Build() const;
    nlohmann::json Save() const;
    static TerrainData Load(const nlohmann::json& value);
    std::string Key() const;
    bool operator==(const TerrainData& other) const;
};
}
