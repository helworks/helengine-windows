#include "platform/windows/painting/win32_paint_surface.hpp"
#include "platform/windows/painting/win32_paint_surface_snapshot.hpp"
#include "platform/windows/win32/win32_render_bridge.hpp"
#include <stdexcept>
namespace helengine::windows {
Win32PaintSurface::Win32PaintSurface(std::shared_ptr<Win32PaintSurfaceBackend> provider,Win32RenderManager2D& registry,std::shared_ptr<Win32PaintGpu> gpu)
    :Provider(std::move(provider)),Registry(registry),Gpu(std::move(gpu)) {Provider->SetTargetRetirement([this]{RetirePreview();});Provider->SetTargetChanged([this]{Registry.NotifyTextureContentChanged();});}
void Win32PaintSurface::RetirePreview() {if(Preview) {Registry.ReleaseTexture(Preview); Preview=nullptr;}}
Win32PaintSurface::~Win32PaintSurface() {Dispose();}
bool Win32PaintSurface::get_IsActive() {return Provider&&Provider->IsActive();}
int64_t Win32PaintSurface::get_PendingUploadBytes() {return Provider?Provider->PendingUploadBytes():0;}
int64_t Win32PaintSurface::get_InFlightUploadBytes() {return Provider?Provider->InFlightUploadBytes():0;}
::IPaintSurfaceBackend* Win32PaintSurface::get_Backend() {if(!Provider) throw std::logic_error("Painting surface is disposed"); return Provider.get();}
::RuntimeTexture* Win32PaintSurface::GetPreviewTexture() {
    if(!Provider) throw std::logic_error("Painting surface is disposed");
    auto* native=Provider->PreviewTexture(); if(!native) return nullptr;
    if(!Preview) Preview=Registry.ImportGpuTexture(native,true); return Preview;
}
::IPaintSurfaceSnapshot* Win32PaintSurface::AcquireSnapshot(int64_t revision,bool mipmapped) {
    if(!Provider) throw std::logic_error("Painting surface is disposed");
    const auto handle=Provider->AcquireSnapshot(revision,mipmapped); if(!handle) return nullptr;
    try {return new Win32PaintSurfaceSnapshot(Provider,Registry,Gpu,handle,revision,mipmapped);}
    catch(...) {Provider->ReleaseSnapshot(handle); throw;}
}
void Win32PaintSurface::Dispose() {if(Provider) {Provider->Suspend(); Provider->SetTargetRetirement({}); Provider->SetTargetChanged({}); Provider.reset();}}
}
