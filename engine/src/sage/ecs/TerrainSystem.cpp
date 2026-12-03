#include "sage/ecs/RenderComponents.h"
namespace sage::ecs {
void RefreshTerrainMesh(MeshRendererComponent& mr) {
    auto& terrain=mr.Ref.terrain;terrain.Validate();
    const auto data=terrain.Build();
    mr.MeshPtr=terrain.Enabled ? std::make_shared<Mesh>(data.Vertices,data.Indices,data.Submeshes,true) : nullptr;
    mr.Slots.clear();
    if(!mr.MeshPtr) return;
    mr.Slots.resize(mr.MeshPtr->Submeshes().size());
    for(size_t i=0;i<mr.Slots.size();++i) {
        const auto surface=(size_t)mr.MeshPtr->Submeshes()[i].Material;
        auto material=std::make_shared<Material>();material->Albedo=terrain.Colors[surface];
        mr.Slots[i].Ptr=std::move(material);
    }
}
}
