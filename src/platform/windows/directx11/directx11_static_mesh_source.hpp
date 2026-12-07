#pragma once
#include <DirectXMath.h>
#include <vector>
#include <cstdint>
namespace helengine::windows {
/// <summary>Retains the immutable source geometry needed to rebuild static batches without GPU readback.</summary>
class DirectX11StaticMeshSource final {
public:
    /// <summary>Matches the existing native position/normal/UV upload ABI.</summary>
    struct Vertex {
        /// <summary>Stores local-space position.</summary>
        DirectX::XMFLOAT3 Position;
        /// <summary>Stores local-space surface normal.</summary>
        DirectX::XMFLOAT3 Normal;
        /// <summary>Preserves authored texture coordinates.</summary>
        DirectX::XMFLOAT2 UV;
    };
    /// <summary>Owns the exact uploaded local-space vertices.</summary>
    std::vector<Vertex> Vertices;
    /// <summary>Normalizes both index formats and non-indexed meshes to explicit vertex references.</summary>
    std::vector<uint32_t> Indices;
};
}
