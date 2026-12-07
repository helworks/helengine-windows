#include "platform/windows/painting/win32_paint_surface_snapshot.hpp"
#include "platform/windows/win32/win32_render_bridge.hpp"
#include <algorithm>
#include <stdexcept>
namespace helengine::windows {
/// <summary>Shares one exact GPU allocation, status and renderer import across independently owned leases.</summary>
class Win32PaintSurfaceSnapshot::State final {
public:
    /// <summary>Retains native copy status independently of source-target suspension.</summary>
    std::shared_ptr<Win32PaintSurfaceBackend> Provider;
    /// <summary>Borrows the host registry whose lifetime encloses scene consumer teardown.</summary>
    Win32RenderManager2D& Registry;
    /// <summary>Retains unique allocation counters independently of factory teardown.</summary>
    std::shared_ptr<Win32PaintGpu> Gpu;
    /// <summary>Owns the exact immutable-copy native handle and committed CPU revision.</summary>
    int64_t Handle,Revision;
    /// <summary>Stores packed unique base and mip allocation costs.</summary>
    int64_t BaseBytes=0,MipmapBytes=0;
    /// <summary>Borrows one runtime import shared by all retained aliases.</summary>
    ::RuntimeTexture* Texture=nullptr;
    /// <summary>Counts allocation metadata only after the lease state was successfully constructed.</summary>
    State(std::shared_ptr<Win32PaintSurfaceBackend> provider,Win32RenderManager2D& registry,std::shared_ptr<Win32PaintGpu> gpu,int64_t handle,int64_t revision,bool mipmapped)
        :Provider(std::move(provider)),Registry(registry),Gpu(std::move(gpu)),Handle(handle),Revision(revision) {
        const auto size=Provider->PixelSize(); int width=size[0],height=size[1]; BaseBytes=static_cast<int64_t>(width)*height*4;
        if(mipmapped) while(width>1||height>1) {width=std::max(1,width/2); height=std::max(1,height/2); MipmapBytes+=static_cast<int64_t>(width)*height*4;}
        Gpu->SnapshotBaseBytes+=BaseBytes; Gpu->SnapshotMipmapBytes+=MipmapBytes;
    }
    /// <summary>Retires the final import and handle while native queued commands preserve their own references.</summary>
    ~State() {
        if(Texture) {Registry.ReleaseTexture(Texture); Gpu->RetireSnapshot(Handle,BaseBytes+MipmapBytes);}
        else Provider->ReleaseSnapshot(Handle);
        Gpu->SnapshotBaseBytes-=BaseBytes; Gpu->SnapshotMipmapBytes-=MipmapBytes;
    }
};
Win32PaintSurfaceSnapshot::Win32PaintSurfaceSnapshot(std::shared_ptr<Win32PaintSurfaceBackend> provider,Win32RenderManager2D& registry,std::shared_ptr<Win32PaintGpu> gpu,int64_t handle,int64_t revision,bool mipmapped)
    :Resource(std::make_shared<State>(std::move(provider),registry,std::move(gpu),handle,revision,mipmapped)) {}
Win32PaintSurfaceSnapshot::Win32PaintSurfaceSnapshot(std::shared_ptr<State> resource):Resource(std::move(resource)) {}
Win32PaintSurfaceSnapshot::~Win32PaintSurfaceSnapshot() {Dispose();}
::IPaintSurfaceSnapshot* Win32PaintSurfaceSnapshot::Retain() {if(!Resource) throw std::logic_error("Painting snapshot is disposed"); return new Win32PaintSurfaceSnapshot(Resource);}
int64_t Win32PaintSurfaceSnapshot::get_Revision() {if(!Resource) throw std::logic_error("Painting snapshot is disposed"); return Resource->Revision;}
PaintSubmissionStatus Win32PaintSurfaceSnapshot::get_Status() {if(!Resource) throw std::logic_error("Painting snapshot is disposed"); return Resource->Provider->GetSnapshotStatus(Resource->Handle);}
::RuntimeTexture* Win32PaintSurfaceSnapshot::get_Texture() {
    if(get_Status()!=PaintSubmissionStatus::Completed) throw std::logic_error("Painting snapshot texture is not ready");
    if(!Resource->Texture) Resource->Texture=Resource->Registry.ImportGpuTexture(Resource->Provider->SnapshotTexture(Resource->Handle),true);
    return Resource->Texture;
}
int64_t Win32PaintSurfaceSnapshot::get_BaseBytes() {if(!Resource) throw std::logic_error("Painting snapshot is disposed"); return Resource->BaseBytes;}
int64_t Win32PaintSurfaceSnapshot::get_MipmapBytes() {if(!Resource) throw std::logic_error("Painting snapshot is disposed"); return Resource->MipmapBytes;}
void Win32PaintSurfaceSnapshot::Dispose() {Resource.reset();}
}
