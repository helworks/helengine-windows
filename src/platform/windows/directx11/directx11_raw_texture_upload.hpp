#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <utility>

namespace helengine::windows {
    /// <summary>Uploads authored RGBA8 bytes and optionally generates a complete immutable-content mip chain.</summary>
    class DirectX11RawTextureUpload {
    public:
        /// <summary>Publishes both resources only after successful creation; level zero retains the exact authored bytes.</summary>
        static HRESULT Create(ID3D11Device* device, ID3D11DeviceContext* context, UINT width, UINT height,
            const uint8_t* pixels, bool mipmapped, Microsoft::WRL::ComPtr<ID3D11Texture2D>& texture,
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& view) {
            if (!device || !context || !pixels || !width || !height || width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) return E_INVALIDARG;
            D3D11_TEXTURE2D_DESC description{};
            description.Width=width; description.Height=height; description.MipLevels=mipmapped?0:1;
            description.ArraySize=1; description.Format=DXGI_FORMAT_R8G8B8A8_UNORM; description.SampleDesc.Count=1;
            description.Usage=D3D11_USAGE_DEFAULT;
            description.BindFlags=D3D11_BIND_SHADER_RESOURCE|(mipmapped?D3D11_BIND_RENDER_TARGET:0);
            description.MiscFlags=mipmapped?D3D11_RESOURCE_MISC_GENERATE_MIPS:0;
            D3D11_SUBRESOURCE_DATA data{}; data.pSysMem=pixels; data.SysMemPitch=width*4;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> uploaded;
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> readable;
            HRESULT result=device->CreateTexture2D(&description,mipmapped?nullptr:&data,&uploaded);
            if (FAILED(result)) return result;
            result=device->CreateShaderResourceView(uploaded.Get(),nullptr,&readable);
            if (FAILED(result)) return result;
            if (mipmapped) {
                context->UpdateSubresource(uploaded.Get(),0,nullptr,pixels,width*4,0);
                context->GenerateMips(readable.Get());
            }
            texture=std::move(uploaded); view=std::move(readable); return S_OK;
        }
    };
}
