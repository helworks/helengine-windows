#pragma once
#include "IPaintSurface.hpp"
#include "platform/windows/painting/win32_paint_surface_backend.hpp"
namespace helengine::windows {
class Win32RenderManager2D;
/// <summary>Owns one mutable face and lends its existing portable raster contract to PaintSession.</summary>
class Win32PaintSurface final : public ::IPaintSurface {
    /// <summary>Retains shared backend resources independently of immutable snapshot leases.</summary>
    std::shared_ptr<Win32PaintSurfaceBackend> Provider;
    /// <summary>Borrows the normal runtime texture registry used by both scene renderers.</summary>
    Win32RenderManager2D& Registry;
    /// <summary>Shares unique immutable allocation accounting and native GPU lifetime.</summary>
    std::shared_ptr<Win32PaintGpu> Gpu;
    /// <summary>Borrows the registry-owned mutable target import until suspension.</summary>
    ::RuntimeTexture* Preview=nullptr;
    /// <summary>Releases the runtime import before the native target is replaced or suspended.</summary>
    void RetirePreview();
public:
    /// <summary>Retains the backend and borrows existing renderer services without creating another Core.</summary>
    Win32PaintSurface(std::shared_ptr<Win32PaintSurfaceBackend> provider,Win32RenderManager2D& registry,std::shared_ptr<Win32PaintGpu> gpu);
    /// <summary>Suspends mutable allocations even when independent immutable leases remain.</summary>
    ~Win32PaintSurface() override;
    /// <summary>Reports whether drawing requires explicit reconfiguration and history replay.</summary>
    bool get_IsActive() override;
    /// <summary>Counts accepted CPU packet storage awaiting GPU admission.</summary>
    int64_t get_PendingUploadBytes() override;
    /// <summary>Counts upload storage retained by pending native submissions.</summary>
    int64_t get_InFlightUploadBytes() override;
    /// <summary>Borrows the backend only while this wrapper remains undisposed.</summary>
    ::IPaintSurfaceBackend* get_Backend() override;
    /// <summary>Submits pending marks before lending the same-queue premultiplied target.</summary>
    ::RuntimeTexture* GetPreviewTexture() override;
    /// <summary>Acquires the exact immutable revision or returns null for bounded-queue retry.</summary>
    ::IPaintSurfaceSnapshot* AcquireSnapshot(int64_t revision,bool mipmapped) override;
    /// <summary>Releases mutable resources exactly once without invalidating immutable snapshots.</summary>
    void Dispose() override;
};
}
