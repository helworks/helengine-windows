#pragma once
#include "platform/windows/directx11/directx11_static_mesh_batch.hpp"
#include <unordered_map>
#include <string>
namespace helengine::windows {
/// <summary>Retains per-camera/pass static buffers while preserving barriers between incompatible ordered submissions.</summary>
class DirectX11StaticBatchQueue final {
public:
    /// <summary>Collects current compatible contributions and owns their last uploaded combined mesh.</summary>
    struct Group {
        /// <summary>Owns the exact current source contributions in submission order.</summary>
        std::vector<DirectX11StaticMeshItem> Pending;
        /// <summary>Retains stable identity and GPU resources across unchanged frames.</summary>
        DirectX11StaticMeshBatch Batch;
        /// <summary>Marks visibility in the current camera/pass traversal.</summary>
        bool Used=false;
    };
    /// <summary>Owns cached groups indexed by compatibility signature and ordered barrier number.</summary>
    std::unordered_map<std::string,std::unique_ptr<Group>> Groups;
    /// <summary>Preserves first-appearance group order inside each opaque run.</summary>
    std::vector<Group*> Pending;
    /// <summary>Separates opaque runs divided by moving, transparent or unsupported geometry.</summary>
    uint32_t Run=0;
    /// <summary>Begins a fresh traversal without discarding retained static buffers.</summary>
    void Begin(){Pending.clear();Run=0;for(auto& entry:Groups){entry.second->Used=false;entry.second->Pending.clear();}}
    /// <summary>Appends one validated source to its compatible run without rebuilding geometry.</summary>
    void Add(std::string key,const DirectX11StaticMeshItem& item){
        key.append(reinterpret_cast<const char*>(&Run),sizeof(Run));
        auto& group=Groups[key];if(!group)group=std::make_unique<Group>();
        if(!group->Used){group->Used=true;Pending.push_back(group.get());}
        group->Pending.push_back(item);
    }
    /// <summary>Ends the current run after the renderer submits its combined draws.</summary>
    void Barrier(){Pending.clear();++Run;}
    /// <summary>Releases disappeared geometry after a complete traversal without touching live owners.</summary>
    void End(){for(auto it=Groups.begin();it!=Groups.end();){if(!it->second->Used)it=Groups.erase(it);else ++it;}}
};
}
