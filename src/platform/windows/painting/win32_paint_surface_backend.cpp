#include "platform/windows/painting/win32_paint_surface_backend.hpp"
#include "platform/windows/painting/win32_paint_gpu_state.hpp"
#include "PaintCanvasDescriptor.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace helengine::windows {
Win32PaintSurfaceBackend::Win32PaintSurfaceBackend(std::shared_ptr<Win32PaintGpu> gpu,PaintCanvasDescriptor* canvas):Gpu(std::move(gpu)) {Reconfigure(canvas);}
Win32PaintSurfaceBackend::~Win32PaintSurfaceBackend() {
    Suspend(); for(auto ticket:Tickets) Gpu->Release(ticket,false);
}
void Win32PaintSurfaceBackend::Collect() {
    Gpu->Collect();
    for(auto it=Tickets.begin();it!=Tickets.end();) {
        auto status=Gpu->Status(*it,false);
        if(status==PaintSubmissionStatus::Failed&&CurrentTickets.contains(*it)&&SUCCEEDED(Failure)) Failure=Gpu->Failure(*it);
        if(status!=PaintSubmissionStatus::Pending&&Released.contains(*it)) {
            Gpu->Release(*it,false); CurrentTickets.erase(*it); Released.erase(*it); it=Tickets.erase(it);
        } else ++it;
    }
    Win32PaintGpu::Check(Failure,"D3D11 painting submission failed; reconfigure and replay required");
}
void Win32PaintSurfaceBackend::Reconfigure(PaintCanvasDescriptor* canvas) {
    if(!canvas||!canvas->IsValid()) throw std::invalid_argument("Invalid painting canvas");
    if(!Gpu->IsReady()) throw std::logic_error("Native painting shaders are not ready");
    D3D11_TEXTURE2D_DESC desc{}; desc.Width=canvas->PixelWidth; desc.Height=canvas->PixelHeight;
    desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1; desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.Usage=D3D11_USAGE_DEFAULT; desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> target; Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
    Win32PaintGpu::Check(Gpu->Device->CreateTexture2D(&desc,nullptr,&target),"Create painting target");
    Win32PaintGpu::Check(Gpu->Device->CreateRenderTargetView(target.Get(),nullptr,&view),"Create painting output view");
    Suspend(); Target=std::move(target); TargetView=std::move(view); Failure=S_OK;
    Width=canvas->PixelWidth; Height=canvas->PixelHeight; MaxStamps=canvas->MaxStamps;
    ScaleX=static_cast<float>(Width/canvas->Width); ScaleY=static_cast<float>(Height/canvas->Height);
    OriginX=canvas->OriginX; OriginY=canvas->OriginY; Clear=true;
}
void Win32PaintSurfaceBackend::Suspend() {
    if(Target&&TargetRetirement) TargetRetirement();
    TargetView.Reset(); Target.Reset(); Pending.clear(); std::vector<uint8_t>().swap(RasterBase); PendingStamps=0; Clear=false; CurrentTickets.clear();
}
void Win32PaintSurfaceBackend::ConfigureClip(std::span<const float> triangles) {
    if(triangles.size()>1860||triangles.size()%6) throw std::invalid_argument("Invalid painting clip triangle count");
    std::vector<std::array<float,4>> clip; clip.reserve(triangles.size()/2);
    for(size_t index=0;index<triangles.size();index+=2) {
        float x=triangles[index],y=triangles[index+1];
        if(!std::isfinite(x)||!std::isfinite(y)||x<0||x>1||y<0||y>1) throw std::invalid_argument("Invalid painting clip UV coordinate");
        clip.push_back({x,y,0,0});
    }
    Clip=std::move(clip);
}
void Win32PaintSurfaceBackend::Reset(int64_t revision) {
    if(!Target) throw std::logic_error("Painting surface is suspended");
    Collect(); Pending.clear(); std::vector<uint8_t>().swap(RasterBase); PendingStamps=0; Clear=true; Revision=revision;
}
void Win32PaintSurfaceBackend::RestoreRaster(Array<uint8_t>* pixels,int32_t width,int32_t height,int64_t revision) {
    if(!Target||width!=Width||height!=Height||!pixels||pixels->Length!=int64_t(width)*height*4) throw std::invalid_argument("Invalid raster checkpoint restore");
    std::vector<uint8_t> copy(pixels->Data,pixels->Data+pixels->Length);
    Reset(revision);RasterBase=std::move(copy);
}
void Win32PaintSurfaceBackend::Append(Array<PaintStamp>* stamps,int32_t count,PaintBlendMode mode,int64_t revision) {
    if(!Target) throw std::logic_error("Painting surface is suspended");
    Collect();
    if(!stamps||count<0||count>stamps->Length||count>MaxStamps-PendingStamps||(mode!=PaintBlendMode::Paint&&mode!=PaintBlendMode::Erase))
        throw std::invalid_argument("Invalid or over-budget painting mark batch");
    for(int32_t index=0;index<count;++index) {
        const auto& mark=stamps->Data[index];
        if(!std::isfinite(mark.X)||!std::isfinite(mark.Y)||!std::isfinite(mark.Radius)||mark.Radius<=0||mark.Radius>65536
            ||!std::isfinite(mark.Red)||!std::isfinite(mark.Green)||!std::isfinite(mark.Blue)||!std::isfinite(mark.Opacity)
            ||!std::isfinite(mark.Blur)||mark.Blur<0||mark.Blur>1
            ||mark.Red<0||mark.Red>1||mark.Green<0||mark.Green>1||mark.Blue<0||mark.Blue>1||mark.Opacity<0||mark.Opacity>1
            ||!std::isfinite(static_cast<float>((mark.X-OriginX)*ScaleX))||!std::isfinite(static_cast<float>((mark.Y-OriginY)*ScaleY)))
            throw std::invalid_argument("Nonfinite or invalid painting mark");
    }
    const bool erase=mode==PaintBlendMode::Erase;
    for(int32_t index=0;index<count;++index) {
        if(Pending.empty()||Pending.back().Erase!=erase||Pending.back().Stamps.size()==1024) {
            Batch batch; batch.Erase=erase; batch.Stamps.reserve(1024); Pending.push_back(std::move(batch));
        }
        const auto& mark=stamps->Data[index];
        Pending.back().Stamps.push_back({static_cast<float>((mark.X-OriginX)*ScaleX),static_cast<float>((mark.Y-OriginY)*ScaleY),
            static_cast<float>(mark.Radius*ScaleX),static_cast<float>(mark.Radius*ScaleY),static_cast<float>(mark.Red),static_cast<float>(mark.Green),static_cast<float>(mark.Blue),static_cast<float>(mark.Opacity),static_cast<float>(mark.Blur),mark.FillCanvas?1.f:0.f,0,0});
        if(mark.FillCanvas) {
            auto& instance=Pending.back().Stamps.back();instance[0]=Width*.5f;instance[1]=Height*.5f;instance[2]=Width*.5f;instance[3]=Height*.5f;
        }
    }
    PendingStamps+=count; Revision=revision;
}
int64_t Win32PaintSurfaceBackend::PendingUploadBytes() const {
    int64_t bytes=static_cast<int64_t>(Clip.capacity())*16+RasterBase.size();
    for(const auto& batch:Pending) bytes+=static_cast<int64_t>(batch.Stamps.capacity())*48;
    return bytes;
}
int64_t Win32PaintSurfaceBackend::InFlightUploadBytes() {
    Collect(); int64_t bytes=0; for(auto ticket:Tickets) bytes+=Gpu->UploadBytes(ticket); return bytes;
}
Microsoft::WRL::ComPtr<ID3D11Buffer> Win32PaintSurfaceBackend::Buffer(const void* bytes,UINT size) {
    D3D11_BUFFER_DESC desc{}; desc.ByteWidth=size; desc.Usage=D3D11_USAGE_IMMUTABLE; desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA data{}; data.pSysMem=bytes; Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
    Win32PaintGpu::Check(Gpu->Device->CreateBuffer(&desc,&data,&buffer),"Create painting immutable upload"); return buffer;
}
int64_t Win32PaintSurfaceBackend::Submit() {
    if(!Target) throw std::logic_error("Painting surface is suspended");
    Collect(); if(!Clear&&Pending.empty()) return 0; if(!Gpu->HasCapacity()) return 0;
    std::vector<Microsoft::WRL::ComPtr<ID3D11Buffer>> buffers; buffers.reserve(Pending.size()+2);
    int64_t bytes=0;
    if(!Pending.empty()) {
        const float canvas[]={static_cast<float>(Width),static_cast<float>(Height),0,0};
        std::array<float,4+930*4> clip{}; clip[0]=static_cast<float>(Clip.size()/3);
        if(!Clip.empty()) std::memcpy(clip.data()+4,Clip.data(),Clip.size()*16);
        buffers.push_back(Buffer(canvas,sizeof(canvas))); buffers.push_back(Buffer(clip.data(),sizeof(clip))); bytes+=sizeof(canvas)+sizeof(clip);
        for(const auto& batch:Pending) {
            std::array<std::array<float,12>,1024> stamps{};
            std::copy(batch.Stamps.begin(),batch.Stamps.end(),stamps.begin());
            buffers.push_back(Buffer(stamps.data(),sizeof(stamps))); bytes+=sizeof(stamps);
        }
    }
    const auto ticket=Gpu->Begin(Target.Get(),false,buffers,bytes); if(!ticket) return 0;
    // Allocate status ownership before submitting native commands so a host allocation failure cannot lose a live ticket.
    try {Tickets.insert(ticket); CurrentTickets.insert(ticket);} catch(...) {Tickets.erase(ticket); CurrentTickets.erase(ticket); Gpu->End(ticket); Gpu->Release(ticket,false); throw;}
    {
        Win32PaintGpuState saved(Gpu->Context.Get()); auto* context=Gpu->Context.Get();
        ID3D11ShaderResourceView* empty[26]{}; context->PSSetShaderResources(0,26,empty);
        auto* view=TargetView.Get(); context->OMSetRenderTargets(1,&view,nullptr);
        if(Clear) {
            if(RasterBase.empty()){const float transparent[4]{};context->ClearRenderTargetView(view,transparent);}
            else{context->OMSetRenderTargets(0,nullptr,nullptr);context->UpdateSubresource(Target.Get(),0,nullptr,RasterBase.data(),Width*4,0);context->OMSetRenderTargets(1,&view,nullptr);}
        }
        if(!Pending.empty()) {
            const D3D11_VIEWPORT viewport{0,0,static_cast<float>(Width),static_cast<float>(Height),0,1}; context->RSSetViewports(1,&viewport);
            context->RSSetState(Gpu->Rasterizer.Get()); context->OMSetDepthStencilState(Gpu->Depth.Get(),0);
            context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(Gpu->Vertex.Get(),nullptr,0); context->PSSetShader(Gpu->Pixel.Get(),nullptr,0);
            ID3D11Buffer* constants[]={nullptr,buffers[0].Get(),buffers[1].Get()};
            context->VSSetConstantBuffers(0,3,constants); context->PSSetConstantBuffers(0,3,constants);
            for(size_t index=0;index<Pending.size();++index) {
                const auto& batch=Pending[index]; auto* stamps=buffers[index+2].Get(); context->VSSetConstantBuffers(0,1,&stamps);
                context->OMSetBlendState(batch.Erase?Gpu->EraseBlend.Get():Gpu->PaintBlend.Get(),nullptr,0xffffffffu);
                context->DrawInstanced(6,static_cast<UINT>(batch.Stamps.size()),0,0);
            }
        }
    }
    Gpu->End(ticket); Pending.clear(); std::vector<uint8_t>().swap(RasterBase); PendingStamps=0; Clear=false;
    if(TargetChanged) TargetChanged();
    return ticket;
}
PaintSubmissionStatus Win32PaintSurfaceBackend::GetSubmissionStatus(int64_t ticket) {
    if(!Tickets.contains(ticket)||Released.contains(ticket)) throw std::invalid_argument("Unknown painting submission");
    return Gpu->Status(ticket,false);
}
void Win32PaintSurfaceBackend::ReleaseSubmission(int64_t ticket) {
    if(!Tickets.contains(ticket)||!Released.insert(ticket).second) throw std::invalid_argument("Unknown painting submission release");
    Collect();
}
ID3D11Texture2D* Win32PaintSurfaceBackend::PreviewTexture() {
    if(!Target) throw std::logic_error("Painting surface is suspended");
    Collect(); if(Clear||!Pending.empty()) {auto ticket=Submit(); if(ticket) ReleaseSubmission(ticket);}
    // Queue pressure delays new marks, but must not hide already ordered ink. A pending clear
    // still forbids sampling: the allocation is either uninitialized or belongs to an older replay.
    return Clear?nullptr:Target.Get();
}
int64_t Win32PaintSurfaceBackend::AcquireSnapshot(int64_t revision,bool mipmapped) {
    if(!Target) throw std::logic_error("Painting surface is suspended");
    Collect(); if(revision!=Revision) throw std::invalid_argument("Painting snapshot revision mismatch");
    // A visible preview may lag accepted input. Immutable canonical copies must include every mark.
    if(!PreviewTexture()||!Pending.empty()||!Gpu->HasCapacity()) return 0;
    D3D11_TEXTURE2D_DESC desc{}; Target->GetDesc(&desc); desc.MipLevels=mipmapped?0:1; desc.MiscFlags=mipmapped?D3D11_RESOURCE_MISC_GENERATE_MIPS:0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> copy; Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    Win32PaintGpu::Check(Gpu->Device->CreateTexture2D(&desc,nullptr,&copy),"Create painting immutable snapshot");
    Win32PaintGpu::Check(Gpu->Device->CreateShaderResourceView(copy.Get(),nullptr,&view),"Create painting immutable snapshot view");
    const auto handle=Gpu->Begin(copy.Get(),true,{},0,view.Get()); if(!handle) return 0;
    {
        Win32PaintGpuState saved(Gpu->Context.Get()); auto* context=Gpu->Context.Get();
        context->OMSetRenderTargets(0,nullptr,nullptr);
        context->CopySubresourceRegion(copy.Get(),0,0,0,0,Target.Get(),0,nullptr);
        if(mipmapped) context->GenerateMips(view.Get());
    }
    Gpu->End(handle); return handle;
}
PaintSubmissionStatus Win32PaintSurfaceBackend::GetSnapshotStatus(int64_t snapshot) {return Gpu->Status(snapshot,true);}
void Win32PaintSurfaceBackend::ReleaseSnapshot(int64_t snapshot) {Gpu->Release(snapshot,true);}
ID3D11Texture2D* Win32PaintSurfaceBackend::SnapshotTexture(int64_t snapshot) {return Gpu->SnapshotTexture(snapshot);}
}
