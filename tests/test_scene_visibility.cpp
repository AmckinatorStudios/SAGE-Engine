#include "TestFramework.h"

#include "sage/scene/Scene.h"

TEST(Visibility_hidden_ancestor_affects_every_depth) {
    Scene scene;
    auto root = scene.CreateFolder("Root");
    std::vector<entt::entity> chain{root.Entity()};
    for (int i = 0; i < 256; ++i) {
        auto child = scene.CreateEmptyObject("Child");
        scene.SetParent(child.Entity(), chain.back());
        chain.push_back(child.Entity());
    }
    auto& reg = scene.Registry();
    for (auto e : chain) CHECK_FALSE(scene.IsHidden(e));
    reg.emplace<HiddenComponent>(root.Entity());
    for (auto e : chain) CHECK_TRUE(scene.IsHidden(e));
    reg.remove<HiddenComponent>(root.Entity());
    for (auto e : chain) CHECK_FALSE(scene.IsHidden(e));

    reg.emplace<HiddenComponent>(chain[128]);
    for (size_t i = 0; i < chain.size(); ++i)
        CHECK_TRUE(scene.IsHidden(chain[i]) == (i >= 128));

    scene.SetParent(chain[200], entt::null);
    CHECK_TRUE(scene.IsHidden(chain[199]));
    CHECK_FALSE(scene.IsHidden(chain.back()));
    scene.SetParent(chain[200], chain[199]);
    CHECK_TRUE(scene.IsHidden(chain.back()));
}

TEST(Visibility_handles_missing_and_destroyed_parents) {
    Scene scene;
    CHECK_FALSE(scene.IsHidden(entt::null));
    auto parent = scene.CreateEmptyObject("Parent");
    auto child = scene.CreateEmptyObject("Child");
    scene.SetParent(child.Entity(), parent.Entity());
    scene.Registry().destroy(parent.Entity());
    CHECK_FALSE(scene.IsHidden(parent.Entity()));
    CHECK_FALSE(scene.IsHidden(child.Entity()));
    scene.Registry().emplace<HiddenComponent>(child.Entity());
    CHECK_TRUE(scene.IsHidden(child.Entity()));
}

TEST(Visibility_corrupt_cycles_terminate_and_still_find_hidden_nodes) {
    Scene scene;
    auto& reg = scene.Registry();
    // Raw registry entities also count toward the traversal bound.
    std::vector<entt::entity> chain;
    for (int i = 0; i < 128; ++i) chain.push_back(reg.create());
    for (size_t i = 0; i < chain.size(); ++i) {
        auto& h = reg.emplace<HierarchyComponent>(chain[i]);
        h.Parent = chain[(i + 1) % chain.size()];
    }
    CHECK_FALSE(scene.IsHidden(chain.front()));
    reg.emplace<HiddenComponent>(chain.back());
    CHECK_TRUE(scene.IsHidden(chain.front()));
    reg.remove<HiddenComponent>(chain.back());
    reg.get<HierarchyComponent>(chain.front()).Parent = chain.front();
    CHECK_FALSE(scene.IsHidden(chain.front()));
}
