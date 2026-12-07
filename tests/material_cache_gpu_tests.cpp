#include "platform/windows/directx11/directx11_constant_data_pool.hpp"
#include "platform/windows/directx11/directx11_prepared_material.hpp"
#include <d3d11.h>
#include "platform/windows/directx11/directx11_material_texture_batch.hpp"
#include <wrl/client.h>
#include <array>
#include <cstring>
#include <iostream>
using namespace helengine::windows;
using Microsoft::WRL::ComPtr;
/// <summary>Exercises immutable D3D11 content sharing and actual readback on the Windows WARP device without opening a window.</summary>
class MaterialCacheGpuTests {
    /// <summary>Converts failed Direct3D calls to a test failure with the operation context.</summary>
    static void Check(HRESULT result,const char* operation){if(FAILED(result))throw std::runtime_error(operation);}
    /// <summary>Creates the same immutable constant-buffer contract consumed by the Windows material bridge.</summary>
    static ComPtr<ID3D11Buffer> Create(ID3D11Device* device,std::span<const uint8_t> bytes){
        D3D11_BUFFER_DESC description{};description.ByteWidth=static_cast<UINT>(bytes.size());description.Usage=D3D11_USAGE_IMMUTABLE;description.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA initial{};initial.pSysMem=bytes.data();ComPtr<ID3D11Buffer> buffer;
        Check(device->CreateBuffer(&description,&initial,buffer.GetAddressOf()),"Create immutable constant buffer");return buffer;
    }
    /// <summary>Compares actual GPU contents using a staging copy; no screenshots or image files are produced.</summary>
    static void Verify(ID3D11Device* device,ID3D11DeviceContext* context,ID3D11Buffer* source,std::span<const uint8_t> bytes){
        D3D11_BUFFER_DESC description{};source->GetDesc(&description);description.Usage=D3D11_USAGE_STAGING;description.BindFlags=0;description.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;Check(device->CreateBuffer(&description,nullptr,staging.GetAddressOf()),"Create staging buffer");context->CopyResource(staging.Get(),source);
        D3D11_MAPPED_SUBRESOURCE mapped{};Check(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"Map staging buffer");
        const bool equal=std::memcmp(mapped.pData,bytes.data(),bytes.size())==0;context->Unmap(staging.Get(),0);
        if(!equal)throw std::runtime_error("Cached constant buffer readback is stale");
    }
    /// <summary>Checks consecutive material batches, duplicate slots and explicit nulls on the actual D3D11 context.</summary>
    static void VerifyTextureBatch(ID3D11Device* device, ID3D11DeviceContext* context) {
        D3D11_TEXTURE2D_DESC desc{}; desc.Width=1; desc.Height=1; desc.MipLevels=1; desc.ArraySize=1;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count=1; desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> texture; Check(device->CreateTexture2D(&desc,nullptr,&texture),"Create batch texture");
        ComPtr<ID3D11ShaderResourceView> view; Check(device->CreateShaderResourceView(texture.Get(),nullptr,&view),"Create batch view");
        D3D11_SAMPLER_DESC samplerDesc{}; samplerDesc.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT;
        samplerDesc.AddressU=samplerDesc.AddressV=samplerDesc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.MaxLOD=D3D11_FLOAT32_MAX; samplerDesc.ComparisonFunc=D3D11_COMPARISON_NEVER;
        ComPtr<ID3D11SamplerState> sampler; Check(device->CreateSamplerState(&samplerDesc,&sampler),"Create batch sampler");
        DirectX11MaterialTextureBatch first; first.Set(0,view.Get(),sampler.Get()); first.Set(15,view.Get(),sampler.Get()); first.Apply(context);
        DirectX11MaterialTextureBatch second; second.Set(3,view.Get(),sampler.Get()); second.Set(3,nullptr,nullptr);
        second.Set(7,view.Get(),sampler.Get()); second.Apply(context);
        for(UINT slot=0;slot<16;++slot) {
            ComPtr<ID3D11ShaderResourceView> actualView; ComPtr<ID3D11SamplerState> actualSampler;
            context->PSGetShaderResources(slot,1,&actualView); context->PSGetSamplers(slot,1,&actualSampler);
            if(actualView.Get()!=(slot==7?view.Get():nullptr) || actualSampler.Get()!=(slot==7?sampler.Get():nullptr))
                throw std::runtime_error("Batched material left stale or incorrectly ordered texture bindings");
        }
        DirectX11MaterialTextureBatch empty; empty.Apply(context);
        ComPtr<ID3D11ShaderResourceView> cleared; context->PSGetShaderResources(7,1,&cleared);
        if(cleared)throw std::runtime_error("Empty material batch did not clear the previous view");
        bool rejected=false; try {empty.Set(16,nullptr,nullptr);} catch(const std::out_of_range&) {rejected=true;}
        if(!rejected)throw std::runtime_error("Invalid sampler slot was accepted");
    }
    /// <summary>Reproduces paper b1/t1 collisions on D3D11 and preserves both authored values and ordinary scene defaults.</summary>
    static void VerifySceneRegisterOwnership(ID3D11Device* device,ID3D11DeviceContext* context) {
        std::array<uint8_t,32> paperBytes{};paperBytes[0]=37;
        std::array<uint8_t,64> lightBytes{};lightBytes[0]=81;
        auto paper=Create(device,paperBytes);auto lights=Create(device,lightBytes);
        D3D11_TEXTURE2D_DESC desc{};desc.Width=desc.Height=desc.MipLevels=desc.ArraySize=1;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> texture;Check(device->CreateTexture2D(&desc,nullptr,&texture),"Create paper overlay");
        ComPtr<ID3D11ShaderResourceView> overlay;Check(device->CreateShaderResourceView(texture.Get(),nullptr,&overlay),"Create paper overlay view");
        D3D11_SAMPLER_DESC samplerDesc{};samplerDesc.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samplerDesc.AddressU=samplerDesc.AddressV=samplerDesc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;samplerDesc.MaxLOD=D3D11_FLOAT32_MAX;samplerDesc.ComparisonFunc=D3D11_COMPARISON_NEVER;
        ComPtr<ID3D11SamplerState> sampler;Check(device->CreateSamplerState(&samplerDesc,&sampler),"Create paper sampler");
        ID3D11Buffer* paperBinding=paper.Get();ID3D11ShaderResourceView* overlayBinding=overlay.Get();ID3D11SamplerState* samplerBinding=sampler.Get();
        context->PSSetConstantBuffers(1,1,&paperBinding);context->PSSetShaderResources(1,1,&overlayBinding);context->PSSetSamplers(1,1,&samplerBinding);
        DirectX11PreparedMaterial painting;painting.Constants.push_back({1,{}});painting.Textures.push_back({"Overlay",101,1,nullptr,false});
        painting.BindUnclaimedSceneResources(context,lights.Get(),lights.Get(),nullptr,nullptr);
        ComPtr<ID3D11Buffer> actualBuffer;ComPtr<ID3D11ShaderResourceView> actualView;ComPtr<ID3D11SamplerState> actualSampler;
        context->PSGetConstantBuffers(1,1,&actualBuffer);context->PSGetShaderResources(1,1,&actualView);context->PSGetSamplers(1,1,&actualSampler);
        if(actualBuffer.Get()!=paper.Get()||actualView.Get()!=overlay.Get()||actualSampler.Get()!=sampler.Get())
            throw std::runtime_error("Scene defaults overwrote painted-paper appearance or overlay");
        actualBuffer.Reset();context->PSGetConstantBuffers(2,1,&actualBuffer);
        if(actualBuffer.Get()!=lights.Get())throw std::runtime_error("Unclaimed scene register was not populated");
        DirectX11PreparedMaterial ordinary;ordinary.BindUnclaimedSceneResources(context,lights.Get(),lights.Get(),overlay.Get(),sampler.Get());
        actualBuffer.Reset();context->PSGetConstantBuffers(1,1,&actualBuffer);
        if(actualBuffer.Get()!=lights.Get())throw std::runtime_error("Ordinary material lost its forward-light binding");
        // A declared but missing authored resource remains explicitly null; it never inherits a shadow texture.
        paperBinding=nullptr;overlayBinding=nullptr;samplerBinding=nullptr;
        context->PSSetConstantBuffers(1,1,&paperBinding);context->PSSetShaderResources(1,1,&overlayBinding);context->PSSetSamplers(1,1,&samplerBinding);
        painting.BindUnclaimedSceneResources(context,lights.Get(),lights.Get(),overlay.Get(),sampler.Get());
        actualBuffer.Reset();actualView.Reset();actualSampler.Reset();context->PSGetConstantBuffers(1,1,&actualBuffer);context->PSGetShaderResources(1,1,&actualView);context->PSGetSamplers(1,1,&actualSampler);
        if(actualBuffer||actualView||actualSampler)throw std::runtime_error("Missing authored binding fell back to scene data");
        // Non-paper authored slots also retain ownership, including point-shadow register numbers.
        painting.Constants.push_back({2,{}});painting.Textures.push_back({"Detail",102,2,nullptr,false});painting.Textures.push_back({"Mask",105,5,nullptr,false});
        paperBinding=paper.Get();overlayBinding=overlay.Get();samplerBinding=sampler.Get();
        context->PSSetConstantBuffers(2,1,&paperBinding);context->PSSetShaderResources(2,1,&overlayBinding);context->PSSetShaderResources(5,1,&overlayBinding);context->PSSetSamplers(2,1,&samplerBinding);
        painting.BindUnclaimedSceneResources(context,lights.Get(),lights.Get(),nullptr,nullptr);
        actualBuffer.Reset();actualView.Reset();actualSampler.Reset();context->PSGetConstantBuffers(2,1,&actualBuffer);context->PSGetShaderResources(5,1,&actualView);context->PSGetSamplers(2,1,&actualSampler);
        if(actualBuffer.Get()!=paper.Get()||actualView.Get()!=overlay.Get()||actualSampler.Get()!=sampler.Get())throw std::runtime_error("Scene clearing overwrote another declared register");
    }
public:
    /// <summary>Checks identical-resource reuse and changed contents on a real Windows Direct3D implementation.</summary>
    static void Run(){
        ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
        Check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,device.GetAddressOf(),nullptr,context.GetAddressOf()),"Create WARP device");
        VerifyTextureBatch(device.Get(),context.Get());
        VerifySceneRegisterOwnership(device.Get(),context.Get());
        DirectX11ConstantDataPool<ComPtr<ID3D11Buffer>> pool;std::array<uint8_t,16> bytes{};size_t creates=0;
        auto first=pool.Get(bytes,[&]{++creates;return Create(device.Get(),bytes);});
        auto same=pool.Get(bytes,[&]{++creates;return Create(device.Get(),bytes);});
        if(first!=same || creates!=1)throw std::runtime_error("Unchanged material reuploaded constants");
        Verify(device.Get(),context.Get(),first->Get(),bytes);
        bytes[4]=71;auto changed=pool.Get(bytes,[&]{++creates;return Create(device.Get(),bytes);});
        Verify(device.Get(),context.Get(),changed->Get(),bytes);
        bytes[4]=0;Verify(device.Get(),context.Get(),first->Get(),bytes);
        first.reset();same.reset();if(pool.GetCount()!=1)throw std::runtime_error("Unused constant generation retained");
        changed.reset();if(pool.GetCount()!=0)throw std::runtime_error("Last material owner retained GPU cache content");
    }
};
/// <summary>Runs only on Windows and reports actual D3D11 execution rather than a simulated Linux pass.</summary>
int main(){try{MaterialCacheGpuTests::Run();std::cout<<"PASS native DirectX11 WARP immutable constants sharing and readback\n";}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
