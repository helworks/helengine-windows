#pragma once
#include "IPaintSurfaceBackend.hpp"
#include "platform/windows/painting/win32_paint_gpu.hpp"
#include <array>
#include <functional>
#include <unordered_set>
class PaintCanvasDescriptor;
namespace helengine::windows {
/// <summary>Implements generic per-face GPU raster resources while the portable painting library owns brush and history algorithms.</summary>
class Win32PaintSurfaceBackend final : public ::IPaintSurfaceBackend {
    /// <summary>Retains the host's shared native GPU submission service.</summary>
    std::shared_ptr<Win32PaintGpu> Gpu;
    /// <summary>Owns one transparent mutable RGBA8 target and its output view.</summary>
    Microsoft::WRL::ComPtr<ID3D11Texture2D> Target;
    /// <summary>Binds the mutable target only during offscreen paint passes.</summary>
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> TargetView;
    /// <summary>Copies one instanced packet independently of caller-owned managed arrays.</summary>
    struct Batch {
        /// <summary>Stores exactly the generic shader's 48-byte geometry/color/softness instance contract.</summary>
        std::vector<std::array<float,12>> Stamps;
        /// <summary>Selects source-over painting or destination-out alpha erase.</summary>
        bool Erase=false;
    };
    /// <summary>Retains accepted CPU packets while the shared bounded queue is saturated.</summary>
    std::vector<Batch> Pending;
    /// <summary>Owns normalized numeric face triangles, independent of app mesh types.</summary>
    std::vector<std::array<float,4>> Clip;
    /// <summary>Tracks submitted exact statuses until explicit release and GPU completion.</summary>
    std::unordered_set<int64_t> Tickets,Released,CurrentTickets;
    /// <summary>Retires the owner's runtime preview before changing the underlying native target.</summary>
    std::function<void()> TargetRetirement;
    /// <summary>Invalidates consumers after ordered writes change the mutable target.</summary>
    std::function<void()> TargetChanged;
    /// <summary>Copies document origin in binary64 before local float conversion.</summary>
    double OriginX=0,OriginY=0;
    /// <summary>Stores explicit document-to-target scales and native pixel dimensions.</summary>
    float ScaleX=0,ScaleY=0;
    /// <summary>Preserves the descriptor dimensions across suspension for immutable allocation metadata.</summary>
    int32_t Width=0,Height=0,MaxStamps=0,PendingStamps=0;
    /// <summary>Identifies the exact accepted committed CPU revision.</summary>
    int64_t Revision=0;
    /// <summary>Requests an ordered transparent clear on the next accepted submission.</summary>
    bool Clear=false;
    /// <summary>Exact pending raster replacement, copied before accepting caller storage.</summary>
    std::vector<uint8_t> RasterBase;
    /// <summary>Retains the first active-target GPU failure for every subsequent operation.</summary>
    HRESULT Failure=S_OK;
    /// <summary>Observes abandoned submissions before retiring their status ownership.</summary>
    void Collect();
    /// <summary>Creates one immutable constant buffer using the explicit D3D11 ABI.</summary>
    Microsoft::WRL::ComPtr<ID3D11Buffer> Buffer(const void* bytes,UINT size);
public:
    /// <summary>Uses only the existing player's shared device and queue.</summary>
    Win32PaintSurfaceBackend(std::shared_ptr<Win32PaintGpu> gpu,PaintCanvasDescriptor* canvas);
    /// <summary>Retires mutable allocations and consumer handles without waiting for GPU completion.</summary>
    ~Win32PaintSurfaceBackend() override;
    /// <summary>Reports immutable snapshot allocation dimensions without borrowing the canvas descriptor.</summary>
    std::array<int32_t,2> PixelSize() const {return {Width,Height};}
    /// <summary>Reports whether callers must reconfigure and replay CPU history before painting.</summary>
    bool IsActive() const {return Target!=nullptr;}
    /// <summary>Installs the wrapper's owner-thread preview retirement callback.</summary>
    void SetTargetRetirement(std::function<void()> callback) {TargetRetirement=std::move(callback);}
    /// <summary>Installs the owner-thread notification for actual GPU target writes.</summary>
    void SetTargetChanged(std::function<void()> callback) {TargetChanged=std::move(callback);}
    /// <summary>Copies bounded normalized face-mask triangles, with empty meaning no drawable face.</summary>
    void ConfigureClip(std::span<const float> triangles);
    /// <summary>Counts currently allocated CPU upload packet storage.</summary>
    int64_t PendingUploadBytes() const;
    /// <summary>Counts submitted immutable upload storage still awaiting the GPU.</summary>
    int64_t InFlightUploadBytes();
    /// <summary>Attempts pending painting and preserves already ordered visible ink under queue pressure; a pending clear returns null.</summary>
    ID3D11Texture2D* PreviewTexture();
    /// <summary>Allocates a transparent target transactionally; history replay remains the session's responsibility.</summary>
    void Reconfigure(PaintCanvasDescriptor* canvas) override;
    /// <summary>Retires the mutable target while existing snapshot copies retain independent pixels.</summary>
    void Suspend() override;
    /// <summary>Replaces unsent commands with an ordered transparent clear for the exact revision.</summary>
    void Reset(int64_t revision) override;
    /// <summary>Queues lossless paint-only raster restoration before subsequent marks.</summary>
    void RestoreRaster(Array<uint8_t>* pixels,int32_t width,int32_t height,int64_t revision) override;
    /// <summary>Copies and validates generic mark instances before publishing the new committed revision.</summary>
    void Append(Array<PaintStamp>* stamps,int32_t count,PaintBlendMode mode,int64_t revision) override;
    /// <summary>Queues bounded GPU raster commands or leaves accepted CPU packets intact for retry.</summary>
    int64_t Submit() override;
    /// <summary>Polls the exact owned submission without a CPU wait.</summary>
    PaintSubmissionStatus GetSubmissionStatus(int64_t ticket) override;
    /// <summary>Releases consumer status ownership while preserving in-flight resources and failures.</summary>
    void ReleaseSubmission(int64_t ticket) override;
    /// <summary>Copies the exact committed revision entirely on the GPU, optionally generating its immutable mip chain.</summary>
    int64_t AcquireSnapshot(int64_t revision,bool mipmapped) override;
    /// <summary>Reports immutable copy readiness independently of later source edits.</summary>
    PaintSubmissionStatus GetSnapshotStatus(int64_t snapshot) override;
    /// <summary>Releases an immutable handle safely before or after completion.</summary>
    void ReleaseSnapshot(int64_t snapshot) override;
    /// <summary>Borrows completed immutable pixels while the snapshot handle is retained.</summary>
    ID3D11Texture2D* SnapshotTexture(int64_t snapshot);
};
}
