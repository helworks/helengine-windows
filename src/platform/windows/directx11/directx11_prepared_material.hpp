#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
class RuntimeTexture;
namespace helengine::windows {
/// <summary>Owns resolved native material bindings while dynamic frame/object constants remain owned by the renderer.</summary>
class DirectX11PreparedMaterial final {
public:
    /// <summary>Preserves the exact authored base-color constant for per-vertex static batching.</summary>
    float StaticBaseColor[4]={};
    /// <summary>Only materials with the standard 16-byte color contract may merge across colors.</summary>
    bool HasStaticBaseColor=false;
    /// <summary>Retains an immutable content-shared constant resource, or an explicit missing slot to clear.</summary>
    struct Constant {
        /// <summary>Preserves the original shader register used by both vertex and pixel stages.</summary>
        int32_t Slot;
        /// <summary>Shares GPU ownership with every prepared material using the same exact constant bytes.</summary>
        std::shared_ptr<const Microsoft::WRL::ComPtr<ID3D11Buffer>> Buffer;
    };
    /// <summary>Borrows a resolved texture identity while deferring live resource-view lookup until binding.</summary>
    struct Texture {
        /// <summary>Owns the authored name for diagnostics without borrowing layout storage.</summary>
        std::string Name;
        /// <summary>Preserves the authored unified slot for diagnostics.</summary>
        int32_t UnifiedSlot;
        /// <summary>Stores the pre-resolved native DirectX register.</summary>
        int32_t Slot;
        /// <summary>Borrows the runtime texture under the material's existing ownership contract.</summary>
        RuntimeTexture* Value;
        /// <summary>Resolves the current renderer pixel texture at draw time when the diffuse binding is unset.</summary>
        bool DiffuseFallback;
    };
    /// <summary>Retains authored constant bindings, excluding engine-managed dynamic slots.</summary>
    std::vector<Constant> Constants;
    /// <summary>Retains authored sampled texture identities, excluding engine-managed shadow resources.</summary>
    std::vector<Texture> Textures;
    /// <summary>Preserves declared material constants, including explicit missing values, ahead of scene defaults.</summary>
    bool OwnsConstantRegister(int32_t slot) const {
        for(const auto& binding:Constants) if(binding.Slot==slot) return true;
        return false;
    }
    /// <summary>Preserves declared material textures and their samplers even when the authored texture is null.</summary>
    bool OwnsTextureRegister(int32_t slot) const {
        for(const auto& binding:Textures) if(binding.Slot==slot) return true;
        return false;
    }
    /// <summary>Fills only unclaimed scene registers after material binding; paper b1/t1 must never become light/shadow data.</summary>
    void BindUnclaimedSceneResources(ID3D11DeviceContext* context,ID3D11Buffer* forwardLights,
        ID3D11Buffer* shadows,ID3D11ShaderResourceView* shadowAtlas,ID3D11SamplerState* shadowSampler) const {
        if(!OwnsConstantRegister(1)) context->PSSetConstantBuffers(1,1,&forwardLights);
        if(!OwnsConstantRegister(2)) context->PSSetConstantBuffers(2,1,&shadows);
        if(!OwnsTextureRegister(1)) {
            context->PSSetShaderResources(1,1,&shadowAtlas);
            context->PSSetSamplers(1,1,&shadowSampler);
        }
        for(UINT slot=2;slot<6;++slot) if(!OwnsTextureRegister(static_cast<int32_t>(slot))) {
            ID3D11ShaderResourceView* empty=nullptr;
            context->PSSetShaderResources(slot,1,&empty);
        }
        if(!OwnsTextureRegister(2)) {
            ID3D11SamplerState* empty=nullptr;
            context->PSSetSamplers(2,1,&empty);
        }
    }
};
}
