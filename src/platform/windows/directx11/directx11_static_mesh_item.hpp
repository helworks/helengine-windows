#pragma once
#include "platform/windows/directx11/directx11_static_mesh_source.hpp"
#include <memory>
#include <cstring>
namespace helengine::windows {
/// <summary>Describes one immutable submesh contribution and the exact values that invalidate its combined geometry.</summary>
class DirectX11StaticMeshItem final {
public:
    /// <summary>Retains source ownership across native model replacement.</summary>
    std::shared_ptr<const DirectX11StaticMeshSource> Source;
    /// <summary>Identifies the original drawable for contour ownership and submission diagnostics.</summary>
    const void* Owner=nullptr;
    /// <summary>Preserves the material slot used by the representative draw.</summary>
    int MaterialSlot=0;
    /// <summary>Selects a bounded triangle-list range in the normalized index array.</summary>
    uint32_t First=0,Count=0;
    /// <summary>Transforms local vertices into the shared world-space batch.</summary>
    DirectX::XMFLOAT4X4 World{};
    /// <summary>Preserves per-object base color without separate constant-buffer bindings.</summary>
    DirectX::XMFLOAT4 Color{};
    /// <summary>Preserves the original camera-local object contour identifier.</summary>
    uint32_t Part=0;
    /// <summary>Compares all geometry-affecting data without dereferencing old runtime owners.</summary>
    bool operator==(const DirectX11StaticMeshItem& other) const {
        return Source==other.Source && Owner==other.Owner && MaterialSlot==other.MaterialSlot && First==other.First && Count==other.Count && Part==other.Part
            && std::memcmp(&World,&other.World,sizeof(World))==0 && std::memcmp(&Color,&other.Color,sizeof(Color))==0;
    }
};
}
