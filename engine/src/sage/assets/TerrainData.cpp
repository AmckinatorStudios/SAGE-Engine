#include "sage/assets/TerrainData.h"
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

namespace sage::assets {
namespace {
float Finite(float v, float fallback) { return std::isfinite(v) ? v : fallback; }
}
void TerrainData::Validate() {
    Resolution = std::clamp(Resolution, 2, MaxResolution);
    Size = std::clamp(Finite(Size, 32), .1f, 4096.0f);
    Radius = std::clamp(Finite(Radius, 3), .01f, 4096.0f);
    Strength = std::clamp(Finite(Strength, 2), 0.0f, 100.0f);
    Level = std::clamp(Finite(Level, 0), -10000.0f, 10000.0f);
    Tool = (Brush)std::clamp((int)Tool, 0, 4); Surface = std::clamp(Surface, 0, 3);
    Heights.resize((size_t)(Resolution + 1) * (Resolution + 1), 0);
    Paint.resize((size_t)Resolution * Resolution, 0);
    for (auto& h : Heights) h = std::clamp(Finite(h, 0), -10000.0f, 10000.0f);
    for (auto& p : Paint) p = std::min<unsigned char>(p, 3);
    const size_t previous = PaintSecond.size();
    PaintSecond.resize(Paint.size());
    for (size_t i = previous; i < PaintSecond.size(); ++i) PaintSecond[i] = Paint[i];
    for (auto& p : PaintSecond) p = std::min<unsigned char>(p, 3);
    for (auto& c : Colors) for (int i=0;i<3;++i) c[i]=std::clamp(Finite(c[i], .5f), 0.0f, 1.0f);
}
void TerrainData::Resize(int resolution) {
    Validate();
    const int old = Resolution;
    const auto heights = Heights; const auto paint = Paint; const auto second = PaintSecond;
    Resolution = std::clamp(resolution, 2, MaxResolution);
    Heights.assign((size_t)(Resolution+1)*(Resolution+1), 0);
    Paint.resize((size_t)Resolution*Resolution);
    PaintSecond.resize(Paint.size());
    for (int z=0;z<=Resolution;++z) for(int x=0;x<=Resolution;++x) {
        const float u=(float)x*old/Resolution, v=(float)z*old/Resolution;
        const int a=std::min((int)u, old-1), b=std::min((int)v, old-1);
        auto at=[&](int xx,int zz){return heights[(size_t)zz*(old+1)+xx];};
        Heights[(size_t)z*(Resolution+1)+x]=glm::mix(glm::mix(at(a,b),at(a+1,b),u-a),glm::mix(at(a,b+1),at(a+1,b+1),u-a),v-b);
    }
    for(int z=0;z<Resolution;++z) for(int x=0;x<Resolution;++x) {
        // Sample each new face in the old triangulation, including its diagonal.
        auto sample = [&](float offset) {
            const float u=(x+offset)*old/Resolution, v=(z+offset)*old/Resolution;
            const int xx=std::min((int)u,old-1), zz=std::min((int)v,old-1);
            const size_t i=(size_t)zz*old+xx;
            return u-xx+v-zz <= 1.0f ? paint[i] : second[i];
        };
        Paint[(size_t)z*Resolution+x]=sample(1.0f/3.0f);
        PaintSecond[(size_t)z*Resolution+x]=sample(2.0f/3.0f);
    }
}
bool TerrainData::Apply(glm::vec2 center, float amount) {
    if (!Enabled || !Editing || !std::isfinite(center.x) || !std::isfinite(center.y) ||
        !std::isfinite(amount) || amount <= 0 || !std::isfinite(Radius) || Radius <= 0) return false;
    Validate();
    const auto before=Heights; bool changed=false;
    const float step=Size/Resolution;
    if (Tool==Brush::Paint) {
        if (Strength<=0) return false;
        for(int z=0;z<Resolution;++z) for(int x=0;x<Resolution;++x) {
            const size_t i=(size_t)z*Resolution+x;
            auto paint = [&](unsigned char& value, float offset) {
                const glm::vec2 p((x+offset)*step-Size*.5f,(z+offset)*step-Size*.5f);
                if(glm::distance(p,center)<Radius && value!=Surface) {value=(unsigned char)Surface;changed=true;}
            };
            paint(Paint[i], TrianglePaint ? 1.0f/3.0f : .5f);
            paint(PaintSecond[i], TrianglePaint ? 2.0f/3.0f : .5f);
        }
        return changed;
    }
    for(int z=0;z<=Resolution;++z) for(int x=0;x<=Resolution;++x) {
        const float d=glm::distance(glm::vec2(x*step-Size*.5f,z*step-Size*.5f),center);
        if(d>=Radius) continue;
        const size_t i=(size_t)z*(Resolution+1)+x;
        const float w=(1-d/Radius)*Strength*amount;
        float h=before[i];
        if(Tool==Brush::Raise) h+=w;
        else if(Tool==Brush::Lower) h-=w;
        else if(Tool==Brush::Flatten) h=glm::mix(h,Level,std::min(w,1.0f));
        else {
            float sum=0;int count=0;
            for(int zz=std::max(z-1,0);zz<=std::min(z+1,Resolution);++zz)
                for(int xx=std::max(x-1,0);xx<=std::min(x+1,Resolution);++xx) {sum+=before[(size_t)zz*(Resolution+1)+xx];++count;}
            h=glm::mix(h,sum/count,std::min(w,1.0f));
        }
        h=std::clamp(h,-10000.0f,10000.0f);
        if(h!=Heights[i]) {Heights[i]=h;changed=true;}
    }
    return changed;
}
float TerrainData::HeightAt(glm::vec2 point) const {
    if(Resolution<2 || Resolution>MaxResolution || Size<=0 || !std::isfinite(Size) ||
       !std::isfinite(point.x) || !std::isfinite(point.y) || Heights.size()<(size_t)(Resolution+1)*(Resolution+1)) return 0;
    const float u=std::clamp((point.x/Size+.5f)*Resolution,0.0f,(float)Resolution);
    const float v=std::clamp((point.y/Size+.5f)*Resolution,0.0f,(float)Resolution);
    const int x=std::min((int)u,Resolution-1), z=std::min((int)v,Resolution-1);
    const float fx=u-x, fz=v-z;
    auto h=[&](int xx,int zz){return Heights[(size_t)zz*(Resolution+1)+xx];};
    // Exactly the same diagonal and piecewise planar surface as Build/collision.
    if(fx+fz<=1) return h(x,z)*(1-fx-fz)+h(x+1,z)*fx+h(x,z+1)*fz;
    return h(x+1,z+1)*(fx+fz-1)+h(x,z+1)*(1-fx)+h(x+1,z)*(1-fz);
}
MeshData TerrainData::Build() const {
    TerrainData t=*this;t.Validate();MeshData mesh;
    if(!t.Enabled) return mesh;
    const int n=t.Resolution;const float step=t.Size/n;
    std::vector<Vertex> grid((size_t)(n+1)*(n+1));
    for(int z=0;z<=n;++z) for(int x=0;x<=n;++x) {
        auto& v=grid[(size_t)z*(n+1)+x];v.Position={x*step-t.Size*.5f,t.Heights[(size_t)z*(n+1)+x],z*step-t.Size*.5f};
        v.Normal={0,0,0};v.TexCoords={(float)x/n,(float)z/n};
    }
    std::array<std::vector<unsigned int>,4> buckets;
    for(int z=0;z<n;++z) for(int x=0;x<n;++x) {
        const unsigned int a=z*(n+1)+x,b=a+1,c=a+n+1,d=c+1;
        for(auto i : {a,c,b}) buckets[t.Paint[(size_t)z*n+x]].push_back(i);
        for(auto i : {b,c,d}) buckets[t.PaintSecond[(size_t)z*n+x]].push_back(i);
    }
    for(const auto& indices:buckets) for(size_t i=0;i<indices.size();i+=3) {
        const auto a=indices[i],b=indices[i+1],c=indices[i+2];
        const auto normal=glm::cross(grid[b].Position-grid[a].Position,grid[c].Position-grid[a].Position);
        grid[a].Normal+=normal;grid[b].Normal+=normal;grid[c].Normal+=normal;
    }
    for(auto& v:grid) v.Normal=glm::normalize(v.Normal);
    if(!t.Flat) mesh.Vertices=grid;
    for(int surface=0;surface<4;++surface) {
        const auto& indices=buckets[surface];
        const auto start=(unsigned int)mesh.Indices.size();
        for(size_t i=0;i<indices.size();i+=3) {
            const auto normal=glm::normalize(glm::cross(grid[indices[i+1]].Position-grid[indices[i]].Position,grid[indices[i+2]].Position-grid[indices[i]].Position));
            for(int j=0;j<3;++j) {
                if(t.Flat) {auto v=grid[indices[i+j]];v.Normal=normal;mesh.Indices.push_back((unsigned int)mesh.Vertices.size());mesh.Vertices.push_back(v);}
                else mesh.Indices.push_back(indices[i+j]);
            }
        }
        mesh.Submeshes.push_back({"Surface "+std::to_string(surface+1),start,(unsigned int)mesh.Indices.size()-start,surface});
    }
    return mesh;
}
nlohmann::json TerrainData::Save() const {
    nlohmann::json j={{"enabled",Enabled},{"collision",Collision},{"flat",Flat},{"size",Size},{"resolution",Resolution},{"heights",Heights},{"paint",Paint},
        {"paintSecond",PaintSecond},{"trianglePaint",TrianglePaint},{"editing",Editing},{"tool",(int)Tool},{"radius",Radius},{"strength",Strength},{"level",Level},{"surface",Surface}};
    for(const auto& c:Colors) j["colors"].push_back({c.x,c.y,c.z});
    return j;
}
TerrainData TerrainData::Load(const nlohmann::json& j) {
    TerrainData t;if(!j.is_object()) {t.Validate();return t;}
    t.Enabled=j.value("enabled",true);t.Collision=j.value("collision",true);t.Flat=j.value("flat",true);t.Size=j.value("size",32.0f);
    t.Resolution=std::clamp(j.value("resolution",32),2,MaxResolution);
    const size_t count=(size_t)(t.Resolution+1)*(t.Resolution+1);
    if(auto a=j.find("heights");a!=j.end() && a->is_array()) for(size_t i=0;i<std::min(count,a->size());++i) t.Heights.push_back((*a)[i].get<float>());
    if(auto a=j.find("paint");a!=j.end() && a->is_array()) for(size_t i=0;i<std::min((size_t)t.Resolution*t.Resolution,a->size());++i) t.Paint.push_back((unsigned char)std::clamp((*a)[i].get<int>(),0,3));
    t.TrianglePaint=j.value("trianglePaint",false);
    if(auto a=j.find("paintSecond");a!=j.end() && a->is_array()) for(size_t i=0;i<std::min((size_t)t.Resolution*t.Resolution,a->size());++i) t.PaintSecond.push_back((unsigned char)std::clamp((*a)[i].get<int>(),0,3));
    if(auto a=j.find("colors");a!=j.end() && a->is_array()) for(size_t i=0;i<std::min((size_t)4,a->size());++i) if((*a)[i].is_array() && (*a)[i].size()==3) t.Colors[i]={(*a)[i][0].get<float>(),(*a)[i][1].get<float>(),(*a)[i][2].get<float>()};
    t.Editing=j.value("editing",false);t.Tool=(Brush)j.value("tool",0);t.Radius=j.value("radius",3.0f);t.Strength=j.value("strength",2.0f);t.Level=j.value("level",0.0f);t.Surface=j.value("surface",0);
    t.Validate();return t;
}
std::string TerrainData::Key() const {return Save().dump();}
bool TerrainData::operator==(const TerrainData& other) const {return Save()==other.Save();}
}
