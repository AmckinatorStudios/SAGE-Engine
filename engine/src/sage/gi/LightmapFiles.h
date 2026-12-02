#pragma once

#include <string>

namespace sage::gi {
struct GIState;
namespace detail {
// The writer must preserve the old target on failure, like WriteFileAtomic.
using FileWriter = bool (*)(const std::string&, const std::string&, std::string&);
std::string SavePages(const GIState& state, const std::string& scenePath, FileWriter writer);
}
}
