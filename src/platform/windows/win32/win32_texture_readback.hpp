#pragma once
#include "ITextureReadbackOperation.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <memory>
#include <cstring>
#include <stdexcept>
#include <thread>
namespace helengine::windows {
/// Owns a bounded staging copy; polling never waits for GPU completion or flushes the context.
class Win32TextureReadback final : public ::ITextureReadbackOperation {
    /// Retains the submitting immediate context until copying or cancellation retires.
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> Context;
    /// Retains the staging resource independently of the source runtime wrapper.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> Staging;
    /// Signals completion without mapping a busy resource.
    Microsoft::WRL::ComPtr<ID3D11Query> Completion;
    /// Owns published, tightly packed top-down RGBA bytes.
    std::unique_ptr<Array<uint8_t>> Pixels;
    /// Restricts immediate-context access to the initiating thread.
    std::thread::id Thread = std::this_thread::get_id();
    /// Stores the terminal or pending publication state.
    TextureReadbackStatus Status = TextureReadbackStatus::Pending;
    /// Explains terminal device or mapping failure.
    HeCppString Error;
    /// Stores immutable region dimensions and alpha semantics.
    int32_t Width, Height;
    /// Records source alpha semantics without transforming pixel values.
    bool Premultiplied;
    /// Rejects accidental cross-thread immediate-context use.
    void RequireThread() const { if(Thread != std::this_thread::get_id()) throw std::logic_error("Texture readback must be polled on its initiating thread"); }
    /// Converts device failures into construction errors before publishing an operation.
    static void Check(HRESULT result) { if(FAILED(result)) throw std::runtime_error("Cannot create Windows texture readback: " + std::to_string(result)); }
    /// Ends a failed operation without publishing partial pixels.
    void Fail(HRESULT result) { Error=HeCppString("GPU texture readback failed: " + std::to_string(result)); Status=TextureReadbackStatus::Failed; Staging.Reset(); Completion.Reset(); }
public:
    /// Copies one validated source rectangle; the D3D runtime retains submitted resources on cancellation.
    Win32TextureReadback(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* source,
        int32_t x, int32_t y, int32_t width, int32_t height, bool premultiplied)
        : Context(context), Width(width), Height(height), Premultiplied(premultiplied) {
        if(!device || !context || !source || width<=0 || height<=0 || width>128 || height>128 || x<0 || y<0)
            throw std::invalid_argument("Invalid bounded texture readback");
        D3D11_TEXTURE2D_DESC desc{}; source->GetDesc(&desc);
        if(desc.Format!=DXGI_FORMAT_R8G8B8A8_UNORM || desc.SampleDesc.Count!=1 || uint64_t(x)+width>desc.Width || uint64_t(y)+height>desc.Height)
            throw std::invalid_argument("Readback requires a bounded RGBA8 region");
        Microsoft::WRL::ComPtr<ID3D11Device> owner;source->GetDevice(&owner);
        if(owner.Get()!=device) throw std::invalid_argument("Readback source belongs to another device");
        desc.Width=width;desc.Height=height;desc.MipLevels=1;desc.ArraySize=1;desc.BindFlags=0;desc.MiscFlags=0;
        desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Check(device->CreateTexture2D(&desc,nullptr,&Staging));
        D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};Check(device->CreateQuery(&query,&Completion));
        D3D11_BOX box{UINT(x),UINT(y),0,UINT(x+width),UINT(y+height),1};
        Context->CopySubresourceRegion(Staging.Get(),0,0,0,0,source,0,&box);Context->End(Completion.Get());
    }
    /// Releases CPU ownership without waiting for queued copies.
    ~Win32TextureReadback() override = default;
    /// Reports the last nonblocking poll result.
    TextureReadbackStatus get_Status() override { return Status; }
    /// Returns failure details only after a failed poll.
    HeCppString get_ErrorMessage() override { return Error; }
    /// Returns the requested pixel width.
    int32_t get_Width() override { return Width; }
    /// Returns the requested pixel height.
    int32_t get_Height() override { return Height; }
    /// Preserves source storage semantics for the caller.
    bool get_IsPremultipliedAlpha() override { return Premultiplied; }
    /// Borrows complete pixels until cancel, dispose, or destruction.
    Array<uint8_t>* get_Pixels() override { return Pixels.get(); }
    /// Polls the GPU and copies at most 128 by 128 pixels, honoring native row pitch.
    void Advance() override {
        RequireThread();if(Status!=TextureReadbackStatus::Pending)return;
        HRESULT result=Context->GetData(Completion.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if(result==S_FALSE)return;if(FAILED(result)){Fail(result);return;}
        auto pixels=std::make_unique<Array<uint8_t>>(Width*Height*4);
        D3D11_MAPPED_SUBRESOURCE mapped{};result=Context->Map(Staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
        if(result==DXGI_ERROR_WAS_STILL_DRAWING)return;if(FAILED(result)){Fail(result);return;}
        for(int y=0;y<Height;++y)std::memcpy(pixels->Data+y*Width*4,static_cast<const uint8_t*>(mapped.pData)+y*mapped.RowPitch,Width*4);
        Context->Unmap(Staging.Get(),0);Pixels=std::move(pixels);Status=TextureReadbackStatus::Succeeded;
        Staging.Reset();Completion.Reset();
    }
    /// Invalidates published data immediately; cancellation is permanent and nonblocking.
    void Cancel() override { RequireThread();Pixels.reset();Status=TextureReadbackStatus::Canceled;Staging.Reset();Completion.Reset(); }
    /// Implements the engine's explicit disposal contract.
    void Dispose() override { Cancel(); }
};
}
