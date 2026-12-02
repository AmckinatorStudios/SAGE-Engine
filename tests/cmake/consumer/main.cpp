#include <sage/core/Version.h>
#include <sage/core/FormatVersion.h>
#include <sage/scene/ComponentRegistry.h>
#include <sage/ui/UIStyle.h>

int main() {
    nlohmann::json doc = {{"version", 1}};
    return sage::format::VersionOf(doc, sage::format::Spec{}) == 1 ? 0 : 1;
}
