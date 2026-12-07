#pragma once
#include "platform/windows/directx11/directx11_static_mesh_item.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <limits>
#include <cmath>
#include <climits>
#include <stdexcept>
namespace helengine::windows {
/// <summary>Combines compatible static submeshes into one retained indexed draw; unchanged submissions perform no geometry upload.</summary>
class DirectX11StaticMeshBatch final {
public:
    /// <summary>Stores world geometry with per-vertex material color and object identity.</summary>
    struct Vertex {
        /// <summary>Stores the world-space vertex and normal plus original texture coordinates.</summary>
        DirectX11StaticMeshSource::Vertex Geometry;
        /// <summary>Stores the source material color for interpolation within each triangle.</summary>
        DirectX::XMFLOAT4 Color;
        /// <summary>Preserves original object identity as a noninterpolated shader attribute.</summary>
        uint32_t Part;
    };
    /// <summary>Owns the last successfully uploaded source descriptors.</summary>
    std::vector<DirectX11StaticMeshItem> Items;
    /// <summary>Owns the merged vertex buffer retained between frames.</summary>
    Microsoft::WRL::ComPtr<ID3D11Buffer> Vertices;
    /// <summary>Owns the rebased 32-bit index buffer retained between frames.</summary>
    Microsoft::WRL::ComPtr<ID3D11Buffer> Indices;
    /// <summary>Counts indices consumed by the single batch draw.</summary>
    UINT IndexCount=0;
    /// <summary>Counts successful buffer rebuilds independently from frame and draw counts.</summary>
    uint64_t Rebuilds=0;
    /// <summary>Builds exact merged CPU geometry, including inverse-transpose normals and mirrored winding.</summary>
    static void Merge(const std::vector<DirectX11StaticMeshItem>& items,std::vector<Vertex>& vertices,std::vector<uint32_t>& indices) {
        vertices.clear();indices.clear();
        for(const auto& item:items) {
            if(!item.Source || item.Count%3!=0 || item.First>item.Source->Indices.size() || item.Count>item.Source->Indices.size()-item.First)
                throw std::invalid_argument("Static batch requires a valid triangle-list source range.");
            const auto world=DirectX::XMLoadFloat4x4(&item.World);
            const auto determinant=DirectX::XMMatrixDeterminant(world);
            const float det=DirectX::XMVectorGetX(determinant);
            if(!std::isfinite(det) || std::abs(det)<1e-20f)throw std::invalid_argument("Static batch transform must be finite and invertible.");
            const auto normal=DirectX::XMMatrixTranspose(DirectX::XMMatrixInverse(nullptr,world));
            std::vector<uint32_t> remap(item.Source->Vertices.size(),UINT32_MAX);
            for(uint32_t i=0;i<item.Count;++i) {
                const auto local=item.Source->Indices[item.First+i];
                if(local>=remap.size())throw std::out_of_range("Static batch source index exceeds its vertices.");
                if(remap[local]==UINT32_MAX) {
                    if(vertices.size()>=UINT32_MAX)throw std::overflow_error("Static batch vertex count exceeds 32-bit indices.");
                    const auto& source=item.Source->Vertices[local];Vertex value{};value.Geometry.UV=source.UV;value.Color=item.Color;value.Part=item.Part;
                    DirectX::XMStoreFloat3(&value.Geometry.Position,DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&source.Position),world));
                    DirectX::XMStoreFloat3(&value.Geometry.Normal,DirectX::XMVector3TransformNormal(DirectX::XMLoadFloat3(&source.Normal),normal));
                    remap[local]=static_cast<uint32_t>(vertices.size());vertices.push_back(value);
                }
                indices.push_back(remap[local]);
                // The source path applies the same transform before rasterization; retain its reflected winding.
            }
        }
    }
    /// <summary>Replaces buffers transactionally only when source geometry or placement changed.</summary>
    void Update(ID3D11Device* device,const std::vector<DirectX11StaticMeshItem>& items) {
        if(!device)throw std::invalid_argument("Static batch requires a device.");
        if(Items==items && Vertices)return;
        std::vector<Vertex> vertices;std::vector<uint32_t> indices;Merge(items,vertices,indices);
        if(vertices.empty() || indices.empty())throw std::invalid_argument("An empty static batch cannot be uploaded.");
        if(vertices.size()>UINT_MAX/sizeof(Vertex) || indices.size()>UINT_MAX/sizeof(uint32_t))throw std::overflow_error("Static batch exceeds D3D11 buffer sizes.");
        Microsoft::WRL::ComPtr<ID3D11Buffer> vb,ib;D3D11_BUFFER_DESC desc{};desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;desc.ByteWidth=static_cast<UINT>(vertices.size()*sizeof(Vertex));
        D3D11_SUBRESOURCE_DATA data{};data.pSysMem=vertices.data();
        if(FAILED(device->CreateBuffer(&desc,&data,&vb)))throw std::runtime_error("Create static batch vertex buffer failed.");
        desc.BindFlags=D3D11_BIND_INDEX_BUFFER;desc.ByteWidth=static_cast<UINT>(indices.size()*sizeof(uint32_t));data.pSysMem=indices.data();
        if(FAILED(device->CreateBuffer(&desc,&data,&ib)))throw std::runtime_error("Create static batch index buffer failed.");
        Items=items;Vertices=std::move(vb);Indices=std::move(ib);IndexCount=static_cast<UINT>(indices.size());++Rebuilds;
    }
};
}
