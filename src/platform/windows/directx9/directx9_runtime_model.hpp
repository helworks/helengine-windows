#pragma once
#include "directx9_bootstrap.hpp"
#include "RuntimeModel.hpp"
#include "ModelAsset.hpp"
#include <vector>

namespace helengine::windows {
    /// Owns stable indexed topology and a reusable vertex stream for Core-evaluated skeletal poses.
    class DirectX9RuntimeModel : public RuntimeModel {
    public:
        /// Validates and uploads the authored mesh without reducing any vertex or triangle.
        DirectX9RuntimeModel(IDirect3DDevice9* device, ModelAsset* source);
        /// Uploads one evaluated pose; indices and submesh ranges remain unchanged.
        bool TryUpdateSkinnedVertices(ModelAsset* pose) override;
        /// Releases GPU ownership and the inherited submesh data.
        void Dispose() override;
        /// Position, normal and UV values at the fixed IEEE32 SDK boundary.
        struct Vertex { float X,Y,Z,NX,NY,NZ,U,V; };
        /// Stable managed-pool buffer survives a lost-device reset.
        Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> Vertices;
        /// Stable authored index buffer, never duplicated per pose.
        Microsoft::WRL::ComPtr<IDirect3DIndexBuffer9> Indices;
        /// Number of vertices accepted by this mesh.
        UINT VertexCount = 0;
        /// Number of triangle indices accepted by this mesh.
        UINT IndexCount = 0;
    private:
        /// Reused CPU boundary conversion storage, bounded to one pose.
        std::vector<Vertex> Staging;
    };
}
