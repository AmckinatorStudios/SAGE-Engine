#pragma once

#include <string>

class Scene;
namespace SceneSerializer::detail {
// Shared transaction path; the writer seam allows deterministic disk failures.
using FileWriter = bool (*)(const std::string&, const std::string&, std::string&);
void SaveWithWriter(const Scene& scene, const std::string& path, FileWriter writer);
}
