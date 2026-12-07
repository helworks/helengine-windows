#pragma once
#include "IPaintSurfaceFactory.hpp"
#include "platform/windows/painting/win32_paint_gpu.hpp"
namespace helengine::windows {
class Win32RenderManager2D;
class Win32RenderManager3D;
/// <summary>Connects generic portable painting to the existing player's D3D11 queue and normal runtime material registry.</summary>
class Win32PaintSurfaceFactory final : public ::IPaintSurfaceFactory {
    /// <summary>Borrows the host-owned texture registry whose lifetime encloses all paint consumers.</summary>
    Win32RenderManager2D& Registry;
    /// <summary>Borrows the normal scene material registry.</summary>
    Win32RenderManager3D& Materials;
    /// <summary>Shares bounded asynchronous resource ownership across mutable faces and immutable snapshots.</summary>
    std::shared_ptr<Win32PaintGpu> Gpu;
    /// <summary>Owns one root material; children override only appearance and textures.</summary>
    ::RuntimeMaterial* MaterialRoot=nullptr;
    /// Records one-time registration of the initialized layer shader pair.
    bool LayerShadersRegistered=false;
public:
    /// <summary>Starts generic shader workers on the existing renderer device without creating a window or another Core.</summary>
    Win32PaintSurfaceFactory(Win32RenderManager2D& registry,Win32RenderManager3D& materials);
    /// <summary>Releases the root after the host has disposed app material instances.</summary>
    ~Win32PaintSurfaceFactory() override;
    /// <summary>Returns false while shader compilation is pending; throws retained shader/device failures immediately.</summary>
    bool IsReady();
    /// <summary>Creates a transparent native face and copies normalized clip triangles immediately.</summary>
    ::IPaintSurface* Create(::PaintCanvasDescriptor* canvas,Array<float>* clipTriangles) override;
    /// <summary>Creates an opaque depth-writing two-sided paper material in the standard native material registry.</summary>
    ::RuntimeMaterial* CreateMaterial() override;
    /// <summary>Uses Windows system UUID generation for globally distinct persisted stroke identities.</summary>
    HeCppString CreateStrokeId() override;
    /// <summary>Counts imported immutable pixels retained by an actual pending final-use GPU event after consumer disposal.</summary>
    int64_t get_FrameRetainedSnapshotBytes() override;
    /// <summary>Counts each leased immutable level-zero allocation once.</summary>
    int64_t get_SnapshotBaseBytes() override;
    /// <summary>Counts each leased additional mip allocation once.</summary>
    int64_t get_SnapshotMipmapBytes() override;
    /// <summary>Binds straight base artwork, premultiplied overlay and fixed generic paper appearance through normal properties.</summary>
    void BindMaterial(::RuntimeMaterial* material,::RuntimeTexture* baseImage,::RuntimeTexture* overlay,::byte4 baseColor,int32_t printedFrontSign,float overlayUvScaleX,float overlayUvScaleY) override;
};
}
