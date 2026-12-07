#pragma once
#include "IPaintSurfaceSnapshot.hpp"
#include "platform/windows/painting/win32_paint_surface_backend.hpp"
namespace helengine::windows {
class Win32RenderManager2D;
/// <summary>Owns an independent lease of one immutable GPU revision; aliases share its allocation and imported wrapper.</summary>
class Win32PaintSurfaceSnapshot final : public ::IPaintSurfaceSnapshot {
    /// <summary>Shares exact native copy ownership and renderer registration across retained leases.</summary>
    class State;
    /// <summary>Retains this lease independently of the source face and all other consumers.</summary>
    std::shared_ptr<State> Resource;
    /// <summary>Creates a new lease without allocating more pixels or another runtime import.</summary>
    explicit Win32PaintSurfaceSnapshot(std::shared_ptr<State> resource);
public:
    /// <summary>Takes native snapshot ownership and counts its unique allocation immediately.</summary>
    Win32PaintSurfaceSnapshot(std::shared_ptr<Win32PaintSurfaceBackend> provider,Win32RenderManager2D& registry,std::shared_ptr<Win32PaintGpu> gpu,int64_t handle,int64_t revision,bool mipmapped);
    /// <summary>Releases this lease; queued native commands retain their own COM resources.</summary>
    ~Win32PaintSurfaceSnapshot() override;
    /// <summary>Creates an independent owned lease of the same immutable allocation.</summary>
    ::IPaintSurfaceSnapshot* Retain() override;
    /// <summary>Returns the exact committed revision copied by the GPU.</summary>
    int64_t get_Revision() override;
    /// <summary>Polls readiness without CPU waiting or pixel readback.</summary>
    PaintSubmissionStatus get_Status() override;
    /// <summary>Borrows the ready immutable premultiplied runtime texture.</summary>
    ::RuntimeTexture* get_Texture() override;
    /// <summary>Returns packed level-zero RGBA8 allocation bytes.</summary>
    int64_t get_BaseBytes() override;
    /// <summary>Returns packed additional mip allocation bytes.</summary>
    int64_t get_MipmapBytes() override;
    /// <summary>Releases this lease exactly once while retained aliases remain valid.</summary>
    void Dispose() override;
};
}
