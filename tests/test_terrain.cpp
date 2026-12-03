#include "TestFramework.h"
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include "sage/assets/TerrainData.h"
#include "sage/ecs/RenderComponents.h"
#include "sage/scene/Scene.h"
#include "sage/scene/SceneSerializer.h"
#include "sage/physics/PhysicsScene.h"
#include "sage/physics/PhysicsWorld.h"
#include "sage/scene/Components.h"
using sage::assets::TerrainData;

TEST(Terrain_brush_is_bounded_and_disabled_edits_do_nothing) {
    TerrainData t;t.Resolution=4;t.Size=4;t.Radius=1.1f;t.Strength=1;t.Validate();
    CHECK_TRUE(!t.Apply({0,0},1));
    t.Editing=true;
    CHECK_TRUE(t.Apply({-2,-2},1));
    CHECK_NEAR(t.Heights[0],1,.0001f);
    CHECK_NEAR(t.Heights[24],0,.0001f);
    CHECK_TRUE(!t.Apply({100,100},1));
    CHECK_EQ(t.Heights.size(),(size_t)25);
    t.Radius=0;CHECK_TRUE(!t.Apply({0,0},1));
    t.Radius=1;t.Enabled=false;CHECK_TRUE(!t.Apply({0,0},1));
}
TEST(Terrain_lower_flatten_and_smooth_use_the_original_neighborhood) {
    TerrainData t;t.Resolution=4;t.Size=4;t.Radius=.9f;t.Strength=1;t.Editing=true;t.Validate();
    t.Apply({0,0},2);CHECK_NEAR(t.Heights[12],2,.0001f);
    t.Tool=TerrainData::Brush::Lower;t.Apply({0,0},1);CHECK_NEAR(t.Heights[12],1,.0001f);
    t.Tool=TerrainData::Brush::Flatten;t.Level=3;t.Apply({0,0},1);CHECK_NEAR(t.Heights[12],3,.0001f);
    t.Tool=TerrainData::Brush::Smooth;t.Apply({0,0},1);CHECK_NEAR(t.Heights[12],1.0f/3,.0001f);
    CHECK_NEAR(t.Heights[0],0,.0001f);
}
TEST(Terrain_paint_changes_only_cells_inside_the_radius_and_builds_real_ranges) {
    TerrainData t;t.Resolution=4;t.Size=4;t.Editing=true;t.Tool=TerrainData::Brush::Paint;t.Surface=2;t.Radius=.6f;t.Validate();
    CHECK_TRUE(t.Apply({-1.5f,-1.5f},1));
    CHECK_EQ((int)t.Paint[0],2);CHECK_EQ((int)t.Paint[15],0);
    auto mesh=t.Build();CHECK_EQ(mesh.Submeshes.size(),(size_t)4);
    CHECK_EQ(mesh.Submeshes[2].IndexCount,6u);
    CHECK_EQ(mesh.Submeshes[0].IndexCount,90u);
    CHECK_TRUE(!t.Apply({100,100},1));
}
TEST(Terrain_normals_are_finite_upward_and_flat_or_shared_as_selected) {
    TerrainData t;t.Resolution=4;t.Validate();t.Heights[12]=3;
    auto flat=t.Build();CHECK_EQ(flat.Vertices.size(),(size_t)96);
    for(size_t i=0;i<flat.Vertices.size();i+=3) {
        for(int j=0;j<3;++j) {
            CHECK_TRUE(std::isfinite(flat.Vertices[i+j].Normal.x));
            CHECK_TRUE(flat.Vertices[i+j].Normal.y>0);
            CHECK_NEAR(glm::length(flat.Vertices[i].Normal-flat.Vertices[i+j].Normal),0,.00001f);
        }
    }
    t.Flat=false;auto smooth=t.Build();CHECK_EQ(smooth.Vertices.size(),(size_t)25);
    for(auto& v:smooth.Vertices) CHECK_NEAR(glm::length(v.Normal),1,.00001f);
    CHECK_TRUE(glm::length(smooth.Vertices[7].Normal-flat.Vertices[0].Normal)>.001f);
}
TEST(Terrain_resize_and_data_round_trip_preserve_edges_paint_and_options) {
    TerrainData t;t.Resolution=4;t.Validate();t.Heights[0]=2;t.Heights[24]=4;t.Paint[0]=3;t.Flat=false;t.Collision=false;
    t.Resize(8);CHECK_NEAR(t.Heights[0],2,.0001f);CHECK_NEAR(t.Heights[80],4,.0001f);CHECK_EQ((int)t.Paint[0],3);
    auto loaded=TerrainData::Load(t.Save());CHECK_TRUE(loaded==t);
    auto j=t.Save();j["resolution"]=1000000;loaded=TerrainData::Load(j);
    CHECK_EQ(loaded.Resolution,TerrainData::MaxResolution);
    CHECK_EQ(loaded.Heights.size(),(size_t)129*129);
}
TEST(Terrain_scene_round_trip_recreates_mesh_and_surface_materials) {
    Scene scene("Terrain round trip");auto object=scene.CreateObject("Island");auto& mr=object.Renderer();
    mr.Ref.type=MeshRef::Type::Terrain;mr.Ref.terrain.Resolution=4;mr.Ref.terrain.Validate();
    mr.Ref.terrain.Heights[12]=2;mr.Ref.terrain.Paint[0]=1;mr.Ref.terrain.Colors[1]={.9f,.2f,.1f};
    sage::ecs::RefreshTerrainMesh(mr);
    auto loaded=SceneSerializer::LoadFromString(SceneSerializer::SaveToString(scene));
    CHECK_TRUE(loaded!=nullptr);auto copy=loaded->Get(object.Id());CHECK_TRUE(copy.Valid());
    CHECK_TRUE(copy.Renderer().Ref.type==MeshRef::Type::Terrain);
    CHECK_TRUE(copy.Renderer().Ref.terrain==mr.Ref.terrain);
    CHECK_TRUE(copy.Renderer().MeshPtr!=nullptr);
    CHECK_TRUE(copy.Renderer().Slots[1].Ptr!=nullptr);
    CHECK_NEAR(copy.Renderer().Slots[1].Ptr->Albedo.x,.9f,.0001f);
    copy.Renderer().Ref.terrain.Heights[12]=9;
    CHECK_NEAR(mr.Ref.terrain.Heights[12],2,.0001f);
}

TEST(Terrain_sparse_surface_indices_map_to_the_correct_render_material) {
    Scene scene("Sparse paint");auto object=scene.CreateObject("Island");auto& mr=object.Renderer();
    mr.Ref.type=MeshRef::Type::Terrain;mr.Ref.terrain.Resolution=4;mr.Ref.terrain.Validate();
    mr.Ref.terrain.Paint[0]=3;mr.Ref.terrain.Colors[3]={.9f,.1f,.7f};
    sage::ecs::RefreshTerrainMesh(mr);
    CHECK_EQ(mr.MeshPtr->Submeshes().size(),(size_t)2);
    CHECK_EQ(mr.MeshPtr->Submeshes()[1].Material,3);
    CHECK_NEAR(mr.Slots[1].Ptr->Albedo.z,.7f,.0001f);
}
TEST(Terrain_collision_uses_saved_heights_and_can_be_disabled) {
    using namespace sage::physics;
    Scene scene("Terrain collision");auto terrain=scene.CreateObject("Terrain");
    auto& mr=terrain.Renderer();mr.Ref.type=MeshRef::Type::Terrain;mr.Ref.terrain.Resolution=4;mr.Ref.terrain.Validate();
    for(auto& h:mr.Ref.terrain.Heights) h=2;
    mr.Ref.terrain.TrianglePaint=true;mr.Ref.terrain.Paint[0]=1;mr.Ref.terrain.PaintSecond[0]=3;
    scene.Registry().emplace<RigidBodyComponent>(terrain.Entity(),RigidBodyComponent{BodyType::Static});
    scene.Registry().emplace<ColliderComponent>(terrain.Entity()).Shape=ShapeType::Mesh;
    auto falling=scene.CreateObject("Falling probe");falling.GetTransform().Position={2,6,0};
    scene.Registry().emplace<RigidBodyComponent>(falling.Entity());
    auto& ball=scene.Registry().emplace<ColliderComponent>(falling.Entity());ball.Shape=ShapeType::Sphere;ball.Radius=.5f;
    {
        PhysicsScene physics(PhysicsWorld::DefaultBackend(),scene);
        if(!physics.SupportsQueries()) return;
        physics.Step(scene,1.0f/60);
        auto hit=physics.Raycast({0,10,0},{0,-1,0},20);
        CHECK_TRUE(hit.Hit);CHECK_TRUE(hit.Entity==terrain.Entity());CHECK_NEAR(hit.Distance,8,.05f);
        for(int i=0;i<240;++i) physics.Step(scene,1.0f/60);
        CHECK_NEAR(falling.GetTransform().Position.y,2.5f,.25f);
    }
    mr.Ref.terrain.Collision=false;
    {
        PhysicsScene physics(PhysicsWorld::DefaultBackend(),scene);physics.Step(scene,1.0f/60);
        CHECK_TRUE(!physics.Raycast({0,10,0},{0,-1,0},20).Hit);
    }
}

TEST(Terrain_triangle_paint_is_independent_and_mode_changes_preserve_both_faces) {
    TerrainData t;t.Resolution=2;t.Size=2;t.Editing=true;t.Tool=TerrainData::Brush::Paint;
    t.TrianglePaint=true;t.Surface=1;t.Radius=.1f;t.Validate();
    CHECK_TRUE(t.Apply({-2.0f/3,-2.0f/3},1));
    CHECK_EQ((int)t.Paint[0],1);CHECK_EQ((int)t.PaintSecond[0],0);
    auto first=t.Build();CHECK_EQ(first.Submeshes[1].IndexCount,3u);
    t.Surface=3;CHECK_TRUE(t.Apply({-1.0f/3,-1.0f/3},1));
    CHECK_EQ((int)t.Paint[0],1);CHECK_EQ((int)t.PaintSecond[0],3);
    t.TrianglePaint=false;
    auto squares=t.Build();CHECK_EQ(squares.Submeshes[1].IndexCount,3u);CHECK_EQ(squares.Submeshes[3].IndexCount,3u);
    auto copy=TerrainData::Load(t.Save());CHECK_TRUE(copy==t);CHECK_TRUE(!copy.TrianglePaint);
    copy.TrianglePaint=true;CHECK_EQ((int)copy.PaintSecond[0],3);
    copy.TrianglePaint=false;copy.Surface=2;copy.Radius=.2f;
    CHECK_TRUE(copy.Apply({-.5f,-.5f},1));
    CHECK_EQ((int)copy.Paint[0],2);CHECK_EQ((int)copy.PaintSecond[0],2);
    CHECK_EQ((int)copy.Paint[1],0);CHECK_EQ((int)copy.PaintSecond[1],0);
    t.Resize(2);CHECK_EQ((int)t.Paint[0],1);CHECK_EQ((int)t.PaintSecond[0],3);
}
TEST(Terrain_legacy_paint_inherits_both_faces_and_keeps_geometry_and_normals) {
    TerrainData t;t.Resolution=2;t.Size=2;t.Flat=false;t.Validate();t.Heights[4]=2;
    auto old=t.Save();old.erase("paintSecond");old.erase("trianglePaint");old["paint"]={3,1,0,2};
    const auto legacy=TerrainData::Load(old);
    CHECK_TRUE(!legacy.TrianglePaint);CHECK_TRUE(legacy.Paint==legacy.PaintSecond);
    auto before=legacy.Build();auto changed=legacy;changed.TrianglePaint=true;changed.PaintSecond[0]=2;
    auto after=changed.Build();
    CHECK_EQ(before.Indices.size(),after.Indices.size());CHECK_EQ(before.Vertices.size(),after.Vertices.size());
    for(size_t i=0;i<before.Vertices.size();++i) {
        CHECK_NEAR(glm::length(before.Vertices[i].Position-after.Vertices[i].Position),0,.00001f);
        CHECK_NEAR(glm::length(before.Vertices[i].Normal-after.Vertices[i].Normal),0,.00001f);
    }
    CHECK_EQ(before.Submeshes[3].IndexCount,6u);CHECK_EQ(after.Submeshes[3].IndexCount,3u);
    CHECK_TRUE(TerrainData::Load(changed.Save())==changed);
}
TEST(Terrain_outline_samples_the_same_triangle_planes_as_the_mesh) {
    TerrainData t;t.Resolution=2;t.Size=2;t.Validate();
    t.Heights[0]=0;t.Heights[1]=1;t.Heights[3]=3;t.Heights[4]=8;
    CHECK_NEAR(t.HeightAt({-.75f,-.75f}),1,.00001f);
    CHECK_NEAR(t.HeightAt({-.25f,-.25f}),5,.00001f);
    CHECK_NEAR(t.HeightAt({-.5f,-.5f}),2,.00001f);
}
TEST(Terrain_triangle_scene_snapshots_restore_color_and_mode_for_undo_redo) {
    Scene scene("Triangle snapshots");auto object=scene.CreateObject("Terrain");auto& t=object.Renderer().Ref.terrain;
    object.Renderer().Ref.type=MeshRef::Type::Terrain;t.Resolution=2;t.Validate();
    const auto before=SceneSerializer::SaveToString(scene);
    t.Editing=true;t.TrianglePaint=true;t.Paint[0]=1;t.PaintSecond[0]=3;
    const auto after=SceneSerializer::SaveToString(scene);
    auto undo=SceneSerializer::LoadFromString(before);auto redo=SceneSerializer::LoadFromString(after);
    CHECK_EQ((int)undo->Get(object.Id()).Renderer().Ref.terrain.PaintSecond[0],0);
    const auto& restored=redo->Get(object.Id()).Renderer().Ref.terrain;
    CHECK_TRUE(restored.TrianglePaint);CHECK_EQ((int)restored.Paint[0],1);CHECK_EQ((int)restored.PaintSecond[0],3);
}
