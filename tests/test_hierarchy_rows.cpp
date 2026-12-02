#include "TestFramework.h"
#include <cmath>
#include <new>
#include <imgui.h>
#include "../editor/src/HierarchyRows.h"

using sage::editor::HierarchyRows;

TEST(HierarchyRows_reuses_cache_until_structure_or_expansion_changes) {
    Scene scene;
    const int parent = scene.CreateObject("Parent").Id();
    const int child = scene.CreateObject("Child").Id();
    scene.SetParentById(child, parent);
    HierarchyRows cache;
    CHECK_TRUE(cache.Refresh(scene));
    CHECK_EQ(cache.Rows().size(), (size_t)1);
    CHECK_TRUE(cache.Rows()[0].HasChildren);
    CHECK_FALSE(cache.Refresh(scene));
    scene.Get(parent).SetName("Renamed");
    scene.Get(parent).GetTransform().Position.x = 2.0f;
    CHECK_FALSE(cache.Refresh(scene)); // содержимое строки читается при отрисовке
    cache.SetExpanded(parent, true);
    CHECK_TRUE(cache.Refresh(scene));
    CHECK_TRUE(cache.Order() == (std::vector<int>{parent, child}));
    CHECK_EQ(cache.Rows()[1].Depth, 1);
    CHECK_EQ(cache.Rows()[1].Parent, 0);
    CHECK_EQ(cache.Rows()[0].LastChild, 1);
    CHECK_FALSE(cache.Refresh(scene));
    cache.SetExpanded(parent, false);
    CHECK_TRUE(cache.Refresh(scene));
    CHECK_EQ(cache.Rows().size(), (size_t)1);
}

TEST(HierarchyRows_tracks_creation_deletion_reparenting_and_sibling_order) {
    Scene scene;
    const int a = scene.CreateObject("A").Id();
    const int b = scene.CreateObject("B").Id();
    HierarchyRows cache;
    cache.Refresh(scene);
    CHECK_EQ(scene.MoveObjects({b}, -1, a), 1);
    CHECK_TRUE(cache.Refresh(scene));
    CHECK_TRUE(cache.Order() == (std::vector<int>{b, a}));
    scene.SetParentById(b, a);
    CHECK_TRUE(cache.Refresh(scene));
    CHECK_TRUE(cache.Order() == (std::vector<int>{a}));
    cache.SetExpanded(a, true);
    cache.Refresh(scene);
    CHECK_TRUE(cache.Order() == (std::vector<int>{a, b}));
    const int c = scene.CreateObject("C").Id();
    CHECK_TRUE(cache.Refresh(scene));
    CHECK_TRUE(cache.Order() == (std::vector<int>{c, a, b})); // новый корень имеет Order=0
    scene.RemoveObject(a);
    CHECK_TRUE(cache.Refresh(scene));
    CHECK_TRUE(cache.Order() == (std::vector<int>{c}));
    CHECK_FALSE(cache.Refresh(scene));
}

TEST(HierarchyRows_filters_interface_elements_and_tracks_component_changes) {
    Scene scene;
    GameObject parent = scene.CreateObject("Interface");
    GameObject child = scene.CreateObject("Element");
    scene.SetParent(child.Entity(), parent.Entity());
    HierarchyRows cache;
    cache.Refresh(scene);
    cache.SetExpanded(parent.Id(), true);
    cache.Refresh(scene);
    CHECK_EQ(cache.Rows().size(), (size_t)2);
    scene.Registry().emplace<sage::ui::InterfaceComponent>(parent.Entity());
    scene.Registry().emplace<sage::ui::Element>(child.Entity());
    CHECK_TRUE(cache.Refresh(scene));
    CHECK_EQ(cache.Rows().size(), (size_t)1);
    CHECK_FALSE(cache.Rows()[0].HasChildren);
    scene.Registry().remove<sage::ui::Element>(child.Entity());
    CHECK_TRUE(cache.Refresh(scene));
    CHECK_EQ(cache.Rows().size(), (size_t)2);
}

TEST(HierarchyRows_recycled_id_does_not_reuse_expansion_and_patch_invalidates_order) {
    Scene scene;
    const int a = scene.CreateObject("A").Id();
    const int b = scene.CreateObject("B").Id();
    HierarchyRows cache;
    cache.Refresh(scene);
    cache.SetExpanded(a, true);
    scene.RemoveObject(a);
    scene.CreateObjectWithId("Replacement", a);
    cache.Refresh(scene);
    CHECK_FALSE(cache.Expanded(a));
    const auto entity = scene.Get(b).Entity();
    scene.Registry().get_or_emplace<HierarchyComponent>(entity).Order = -1;
    scene.Registry().patch<HierarchyComponent>(entity);
    CHECK_TRUE(cache.Refresh(scene));
    CHECK_EQ(cache.Order().front(), b);
}

TEST(HierarchyRows_scene_replacement_resets_expansion_even_at_the_same_address) {
    HierarchyRows cache;
    // placement new специально воспроизводит повторное использование адреса
    // сцены при New/Open/Undo: сырого указателя для идентификации недостаточно.
    alignas(Scene) unsigned char storage[sizeof(Scene)];
    Scene* scene = new (storage) Scene;
    auto populate = [](Scene& s) {
        const int parent = s.CreateObject("Parent").Id();
        const int child = s.CreateObject("Child").Id();
        s.SetParentById(child, parent);
        return parent;
    };
    const int parent = populate(*scene);
    cache.Refresh(*scene);
    cache.SetExpanded(parent, true);
    cache.Refresh(*scene);
    CHECK_EQ(cache.Rows().size(), (size_t)2);
    scene->~Scene();
    scene = new (storage) Scene;
    populate(*scene);
    CHECK_TRUE(cache.Refresh(*scene));
    CHECK_EQ(cache.Rows().size(), (size_t)1);
    CHECK_FALSE(cache.Expanded(parent));
    scene->~Scene();
}

TEST(HierarchyRows_large_expanded_tree_keeps_full_order_without_rebuilding) {
    Scene scene;
    const int root = scene.CreateObject("Root").Id();
    for (int i = 0; i < 5000; ++i) {
        const int child = scene.CreateObject("Child").Id();
        scene.SetParentById(child, root);
    }
    HierarchyRows cache;
    cache.Refresh(scene);
    cache.SetExpanded(root, true);
    CHECK_TRUE(cache.Refresh(scene));
    CHECK_EQ(cache.Rows().size(), (size_t)5001);
    CHECK_EQ(cache.Rows()[0].LastChild, 5000);
    const auto* data = cache.Rows().data();
    for (int frame = 0; frame < 100; ++frame) CHECK_FALSE(cache.Refresh(scene));
    CHECK_TRUE(cache.Rows().data() == data);
}

TEST(HierarchyRows_clipping_limits_submission_and_preserves_scroll_extent) {
    ImGuiContext* context = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    const int count = 5001;
    for (int frame = 0; frame < 3; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(300.0f, 300.0f));
        ImGui::Begin("Clipped hierarchy", nullptr, ImGuiWindowFlags_NoSavedSettings);
        if (frame == 1) ImGui::SetScrollY(40000.0f);
        const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
        int submitted = 0;
        int last = -1;
        ImGuiListClipper clipper;
        clipper.Begin(count, rowHeight);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                last = i;
                ++submitted;
                const float y = ImGui::GetCursorPosY();
                ImGui::PushID(i);
                ImGui::SetNextItemOpen(false);
                ImGui::TreeNodeEx("##row", ImGuiTreeNodeFlags_NoTreePushOnOpen, "%s", "");
                ImGui::PopID();
                CHECK_TRUE(std::abs(ImGui::GetCursorPosY() - y - rowHeight) < 0.01f);
            }
        }
        CHECK_TRUE(submitted < 40);
        if (frame == 2) {
            CHECK_TRUE(last > 1000);
            CHECK_TRUE(ImGui::GetScrollY() > 30000.0f);
            CHECK_TRUE(ImGui::GetScrollMaxY() > count * rowHeight - 400.0f);
        }
        ImGui::End();
        ImGui::Render();
    }
    ImGui::DestroyContext(context);
}
