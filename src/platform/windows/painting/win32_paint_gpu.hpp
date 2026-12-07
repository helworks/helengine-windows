#pragma once
#include "platform/windows/directx11/directx11_shader_compilation.hpp"
#include "PaintSubmissionStatus.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <memory>
#include <unordered_map>
#include <cstdint>
#include <span>

namespace helengine::windows {
/// <summary>Shares the existing host device, asynchronous shaders and bounded event-query ownership between painting faces.</summary>
class Win32PaintGpu final {
    /// <summary>Retains submitted native references until completion, including an abandoned consumer's work.</summary>
    struct Submission {
        /// <summary>Signals completion without CPU waits or image readback.</summary>
        Microsoft::WRL::ComPtr<ID3D11Query> Query;
        /// <summary>Reserves final normal-frame retirement before a snapshot lease can become observable.</summary>
        Microsoft::WRL::ComPtr<ID3D11Query> RetirementQuery;
        /// <summary>Owns uploaded immutable stamp/clip constants until their GPU use ends.</summary>
        std::vector<Microsoft::WRL::ComPtr<ID3D11Buffer>> Buffers;
        /// <summary>Retains the target or immutable snapshot allocation through the queued commands.</summary>
        Microsoft::WRL::ComPtr<ID3D11Texture2D> Texture;
        /// <summary>Retains the snapshot view needed for mip generation and later import.</summary>
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> View;
        /// <summary>Records the actual asynchronous query result.</summary>
        PaintSubmissionStatus Status=PaintSubmissionStatus::Pending;
        /// <summary>Preserves the exact native failure instead of replacing it with a success-shaped empty result.</summary>
        HRESULT Failure=S_OK;
        /// <summary>Distinguishes immutable snapshot handles from paint submissions.</summary>
        bool Snapshot=false;
        /// <summary>Prevents polling an event before its matching command-list End has actually been issued.</summary>
        bool Submitted=false;
        /// <summary>Allows a consumer to release pending work without dropping its native resources.</summary>
        bool Released=false;
        /// <summary>Counts retained CPU-to-GPU upload bytes independently from texture storage.</summary>
        int64_t UploadBytes=0;
        /// <summary>Counts immutable pixels retained through normal queued draws after the final lease ends.</summary>
        int64_t FrameRetainedBytes=0;
    };
    /// <summary>Owns CPU-only worker compilation until all generic shader entries are available.</summary>
    std::unique_ptr<DirectX11ShaderCompilation> Compilation;
    /// <summary>Retains native submissions until both completion and explicit consumer release.</summary>
    std::unordered_map<int64_t,Submission> Submissions;
    /// <summary>Allocates process-local native handle identities without reusing live handles.</summary>
    int64_t NextHandle=1;
    /// <summary>Becomes true only after every native pipeline object is available.</summary>
    bool Ready=false;
public:
    /// <summary>Retains the player's existing device, never creates a second adapter or context.</summary>
    Microsoft::WRL::ComPtr<ID3D11Device> Device;
    /// <summary>Uses the same ordered immediate context as normal scene rendering on its owner thread.</summary>
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> Context;
    /// <summary>Owns the generic instanced brush vertex shader.</summary>
    Microsoft::WRL::ComPtr<ID3D11VertexShader> Vertex;
    /// <summary>Owns the premultiplied generic brush coverage fragment shader.</summary>
    Microsoft::WRL::ComPtr<ID3D11PixelShader> Pixel;
    /// <summary>Owns source-over and destination-out equations, including alpha.</summary>
    Microsoft::WRL::ComPtr<ID3D11BlendState> PaintBlend,EraseBlend;
    /// <summary>Disables scene depth tests for UV-space painting.</summary>
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> Depth;
    /// <summary>Disables culling and scissoring for the bounded offscreen target.</summary>
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> Rasterizer;
    /// <summary>Retains the generic face shader binaries for normal material registration.</summary>
    DirectX11ShaderCompilation::Bytecodes Bytecodes;
    /// <summary>Counts each leased immutable base allocation once.</summary>
    int64_t SnapshotBaseBytes=0;
    /// <summary>Counts each leased immutable mip allocation once.</summary>
    int64_t SnapshotMipmapBytes=0;
    /// <summary>Validates explicit same-device services and starts independent shader workers.</summary>
    Win32PaintGpu(ID3D11Device* device,ID3D11DeviceContext* context);
    /// <summary>Publishes native pipelines transactionally; false means shader workers are still pending.</summary>
    bool IsReady();
    /// <summary>Rejects failed native operations with the HRESULT in the diagnostic.</summary>
    static void Check(HRESULT result,const char* operation);
    /// <summary>Polls query objects with DONOTFLUSH and retires abandoned completed resources.</summary>
    void Collect();
    /// <summary>Admits at most eight pending submissions across every surface in this host.</summary>
    bool HasCapacity();
    /// <summary>Creates a query and retains native resources before any caller issues GPU commands.</summary>
    int64_t Begin(ID3D11Texture2D* texture,bool snapshot,std::vector<Microsoft::WRL::ComPtr<ID3D11Buffer>> buffers={},int64_t uploadBytes=0,ID3D11ShaderResourceView* view=nullptr);
    /// <summary>Ends the exact submission and flushes commands without waiting for GPU completion.</summary>
    void End(int64_t handle);
    /// <summary>Polls one live consumer-owned handle, preserving explicit failed status.</summary>
    PaintSubmissionStatus Status(int64_t handle,bool snapshot);
    /// <summary>Returns the retained native error for one live handle without losing device diagnostics.</summary>
    HRESULT Failure(int64_t handle);
    /// <summary>Drops consumer ownership while pending GPU resources remain internally retained.</summary>
    void Release(int64_t handle,bool snapshot);
    /// <summary>Retires an imported immutable allocation after all normal draws already ordered on the shared context.</summary>
    void RetireSnapshot(int64_t handle,int64_t bytes);
    /// <summary>Counts actual immutable allocations whose final frame-use event has not completed.</summary>
    int64_t FrameRetainedSnapshotBytes();
    /// <summary>Borrows a ready immutable texture while the consumer retains its handle.</summary>
    ID3D11Texture2D* SnapshotTexture(int64_t handle);
    /// <summary>Returns actual upload retention for one pending submission.</summary>
    int64_t UploadBytes(int64_t handle);
};
}
