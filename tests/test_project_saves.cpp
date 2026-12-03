#include "TestFramework.h"
#include "sage/assets/SaveGame.h"
#include "sage/assets/AssetDatabase.h"
#include <filesystem>
#include <fstream>

TEST(Project_save_identity_survives_rename_and_separates_equal_names) {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("sage-save-id-" + sage::AssetGuid::Generate().ToString());
    struct Cleanup { fs::path Root; ~Cleanup() { std::error_code ec; fs::remove_all(Root, ec); sage::save::SetGameName(""); } } cleanup{root};
    fs::create_directories(root / "a");
    fs::create_directories(root / "b");
    for (const char* dir : {"a", "b"})
        std::ofstream(root / dir / "project.sageproj") << R"({"name":"MyGame","custom":42})";
    std::string a, b, again, error;
    CHECK_TRUE(sage::save::EnsureProjectSaveId((root / "a").string(), a, error));
    CHECK_TRUE(sage::save::EnsureProjectSaveId((root / "b").string(), b, error));
    CHECK_TRUE(a != b);
    CHECK_TRUE(sage::save::EnsureProjectSaveId((root / "a").string(), again, error));
    CHECK_TRUE(a == again);
    sage::save::SetGameIdentity("MyGame", a);
    const auto first = sage::save::Directory();
    sage::save::SetGameIdentity("MyGame", b);
    CHECK_TRUE(first != sage::save::Directory());
    sage::save::SetGameIdentity("My/Game", a);
    CHECK_TRUE(first == sage::save::Directory());
    fs::rename(root / "a", root / "moved");
    CHECK_TRUE(sage::save::EnsureProjectSaveId((root / "moved").string(), again, error));
    CHECK_TRUE(a == again);
    std::ofstream(root / "b" / "project.sageproj") << R"({"saveId":"../unsafe"})";
    CHECK_FALSE(sage::save::EnsureProjectSaveId((root / "b").string(), b, error));
}
