#include "TestFramework.h"
#include "sage/core/AtomicFile.h"
#include "sage/core/EngineContext.h"
#include "sage/gi/GI.h"
#include "sage/scene/SceneSerializer.h"
#include "sage/scene/SceneSave.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace {
int Calls = 0;
int InterruptAt = 0;
bool InterruptedWrite(const std::string& path, const std::string& bytes, std::string& err) {
    if (++Calls == InterruptAt) {
        std::ofstream partial(std::filesystem::u8path(path + ".partial"), std::ios::binary);
        partial.write(bytes.data(), std::streamsize(bytes.size() / 2));
        partial.close();
        std::_Exit(73); // no stack unwinding or generation cleanup
    }
    return sage::WriteFileAtomic(path, bytes, err);
}
}

int main(int argc, char** argv) {
    sage::ScopedEngineContext context;
    if (argc == 1) return sagetest::RunAll();
    if (argc != 4) return 2;
    Scene scene("crash probe");
    scene.GI = std::make_shared<sage::gi::GIState>();
    scene.GI->Baked = true;
    for (int i = 0; i < 2; ++i) {
        sage::gi::LightmapPage page;
        page.Size = 4;
        page.Texels.assign(16, glm::vec3(std::stof(argv[3])));
        scene.GI->Pages.push_back(std::move(page));
    }
    InterruptAt = std::stoi(argv[2]);
    SceneSerializer::detail::SaveWithWriter(scene, argv[1], InterruptedWrite);
    return 0;
}
