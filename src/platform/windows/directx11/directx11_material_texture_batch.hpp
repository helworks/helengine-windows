#pragma once
#include <d3d11.h>
#include <array>
#include <stdexcept>
namespace helengine::windows {
/// <summary>Submits a complete material texture/sampler set without intermediate clearing or changing draw order.</summary>
class DirectX11MaterialTextureBatch final {
    /// <summary>Borrows live views only until the immediate context retains them during submission.</summary>
    std::array<ID3D11ShaderResourceView*, D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT> Views{};
    /// <summary>Includes explicit null slots so resources from the previous material cannot leak.</summary>
    std::array<ID3D11SamplerState*, D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT> Samplers{};
public:
    /// <summary>Applies layout order in memory; repeated slots retain the last authored binding.</summary>
    void Set(int slot, ID3D11ShaderResourceView* view, ID3D11SamplerState* sampler) {
        if (slot < 0 || slot >= static_cast<int>(Views.size())) throw std::out_of_range("Material texture/sampler slot exceeds Direct3D sampler registers.");
        Views[slot] = view;
        Samplers[slot] = sampler;
    }
    /// <summary>Sends the complete final state in two calls, retaining the existing sixteen-slot clearing contract.</summary>
    void Apply(ID3D11DeviceContext* context) const {
        if (!context) throw std::invalid_argument("Material texture batch requires a device context.");
        context->PSSetShaderResources(0, static_cast<UINT>(Views.size()), Views.data());
        context->PSSetSamplers(0, static_cast<UINT>(Samplers.size()), Samplers.data());
    }
};
}
