#include "directx9_runtime_model.hpp"
#include "directx9_cpu_transfer.hpp"
#include "ModelSubmeshResolver.hpp"
#include <cstring>
#include <limits>
#include <stdexcept>

namespace helengine::windows {
    DirectX9RuntimeModel::DirectX9RuntimeModel(IDirect3DDevice9* device, ModelAsset* source) {
        if (!device || !source || !source->Positions || source->Positions->Length <= 0)
            throw std::invalid_argument("DX9 model requires nonempty positions.");
        VertexCount = source->Positions->Length;
        const bool wide = source->Indices32 && source->Indices32->Length > 0;
        IndexCount = wide ? source->Indices32->Length : (source->Indices16 ? source->Indices16->Length : 0);
        if (!IndexCount || IndexCount % 3 || VertexCount > UINT_MAX / sizeof(Vertex) || IndexCount > UINT_MAX / sizeof(uint32_t))
            throw std::invalid_argument("DX9 model requires valid indexed triangles within SDK buffer limits.");
        for (UINT i=0;i<IndexCount;++i) {
            const uint32_t index = wide ? (*source->Indices32)[i] : (*source->Indices16)[i];
            if (index >= VertexCount) throw std::invalid_argument("DX9 triangle index exceeds vertex count.");
        }
        auto* parts = ModelSubmeshResolver::BuildRuntimeSubmeshes(source);
        SetSubmeshes(parts);
        delete parts;
        set_Id(source->get_Id());
        Staging.resize(VertexCount);
        DirectX9Bootstrap::Check(device->CreateVertexBuffer(VertexCount*sizeof(Vertex), D3DUSAGE_WRITEONLY,
            D3DFVF_XYZ|D3DFVF_NORMAL|D3DFVF_TEX1, D3DPOOL_MANAGED, Vertices.GetAddressOf(), nullptr), "CreateVertexBuffer");
        DirectX9Bootstrap::Check(device->CreateIndexBuffer(IndexCount*(wide?4:2), D3DUSAGE_WRITEONLY,
            wide?D3DFMT_INDEX32:D3DFMT_INDEX16, D3DPOOL_MANAGED, Indices.GetAddressOf(), nullptr), "CreateIndexBuffer");
        void* mapped = nullptr;
        DirectX9Bootstrap::Check(Indices->Lock(0,0,&mapped,0), "IndexBuffer::Lock");
        std::memcpy(mapped,wide?static_cast<void*>(source->Indices32->Data):static_cast<void*>(source->Indices16->Data),IndexCount*(wide?4:2));
        DirectX9Bootstrap::Check(Indices->Unlock(), "IndexBuffer::Unlock");
        if (!TryUpdateSkinnedVertices(source)) throw std::invalid_argument("DX9 mesh has incompatible vertex channels.");
    }
    bool DirectX9RuntimeModel::TryUpdateSkinnedVertices(ModelAsset* pose) {
        if (!pose || !pose->Positions || !pose->Normals || !DirectX9CpuTransfer::CompatiblePose(VertexCount,pose->Positions->Length,pose->Normals->Length,pose->TexCoords?pose->TexCoords->Length:0)) return false;
        for (UINT i=0;i<VertexCount;++i) {
            const auto& p=(*pose->Positions)[i]; const auto& n=(*pose->Normals)[i];
            auto& v=Staging[i];
            v={p.X.ToSingle(),p.Y.ToSingle(),p.Z.ToSingle(),n.X.ToSingle(),n.Y.ToSingle(),n.Z.ToSingle(),0,0};
            if (pose->TexCoords && pose->TexCoords->Length) {const auto& uv=(*pose->TexCoords)[i];v.U=uv.X.ToSingle();v.V=uv.Y.ToSingle();}
        }
        void* mapped=nullptr;
        DirectX9Bootstrap::Check(Vertices->Lock(0,0,&mapped,0), "VertexBuffer::Lock pose");
        std::memcpy(mapped,Staging.data(),Staging.size()*sizeof(Vertex));
        DirectX9Bootstrap::Check(Vertices->Unlock(), "VertexBuffer::Unlock pose");
        SetBounds(pose->BoundsMin,pose->BoundsMax);
        return true;
    }
    void DirectX9RuntimeModel::Dispose() { Vertices.Reset(); Indices.Reset(); Staging.clear(); RuntimeModel::Dispose(); }
}
