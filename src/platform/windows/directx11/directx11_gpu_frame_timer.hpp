#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <cstddef>

namespace helengine::windows {
    /// <summary>Asynchronously sums GPU timestamp segments across all frame outputs, excluding gaps such as Present/VSync.</summary>
    class DirectX11GpuFrameTimer {
    public:
        /// <summary>Creates an empty timer; Initialize must bind the shared immediate device context before recording.</summary>
        DirectX11GpuFrameTimer() = default;
        /// <summary>Closes any outstanding disjoint interval and releases query/context ownership without waiting for the GPU.</summary>
        ~DirectX11GpuFrameTimer();
        /// <summary>Prevents copying pending GPU query ownership into two independent ring consumers.</summary>
        DirectX11GpuFrameTimer(const DirectX11GpuFrameTimer&) = delete;
        /// <summary>Prevents assigning a second consumer to an in-flight query ring.</summary>
        DirectX11GpuFrameTimer& operator=(const DirectX11GpuFrameTimer&) = delete;
        /// <summary>Creates the complete replacement query ring before binding one immediate context; failures preserve the existing ring.</summary>
        void Initialize(ID3D11Device* device, ID3D11DeviceContext* context);
        /// <summary>Closes an active interval and clears pending samples and COM ownership without flushing or blocking.</summary>
        void Reset();
        /// <summary>Starts a shared frame interval; returns false when all eight pending slots are occupied, skipping timing for that frame.</summary>
        bool BeginFrame();
        /// <summary>Starts a rendered output segment before its draw/resolve commands. More than eight segments invalidates the entire sample.</summary>
        void BeginSegment();
        /// <summary>Ends a rendered output segment before Present; skipped frames perform no query work.</summary>
        void EndSegment();
        /// <summary>Finishes the disjoint frame interval and queues its sample; skipped or empty frames never produce a partial duration.</summary>
        void EndFrame();
        /// <summary>Drains completed samples using DONOTFLUSH only and returns the newest valid sum; unavailable, disjoint and invalid samples never block.</summary>
        bool TryGetMilliseconds(double& milliseconds);
        /// <summary>Invalidates pending and currently recording samples after policy/range changes while retaining every in-flight query slot until completion.</summary>
        void DiscardPendingSamples();

    private:
        /// <summary>Raises precise native errors; S_FALSE is handled by the caller as an ordinary unfinished query.</summary>
        static void Check(HRESULT result, const char* operation);
        /// <summary>Number of shared frames allowed in flight without reusing a pending query.</summary>
        static constexpr std::size_t RingSize = 8;
        /// <summary>Maximum rendered outputs included in one complete shared-frame timing sample.</summary>
        static constexpr std::size_t MaximumSegments = 8;
        /// <summary>Owns the immediate context so recorded query commands never reference a released interface.</summary>
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> Context;
        /// <summary>Owns one timestamp-frequency/disjoint query per in-flight shared frame.</summary>
        std::array<Microsoft::WRL::ComPtr<ID3D11Query>, RingSize> DisjointQueries;
        /// <summary>Owns a start/end GPU timestamp pair per rendered output in every frame slot.</summary>
        std::array<std::array<Microsoft::WRL::ComPtr<ID3D11Query>, MaximumSegments * 2>, RingSize> TimestampQueries;
        /// <summary>Stores the complete timestamp-pair count for every pending slot.</summary>
        std::array<std::size_t, RingSize> RecordedSegments{};
        /// <summary>Marks over-capacity or empty frames whose duration must never be presented as a complete shared-frame sample.</summary>
        std::array<bool, RingSize> DiscardedFrames{};
        /// <summary>Next available write slot; advances only after a genuinely recorded frame ends.</summary>
        std::size_t WriteIndex = 0;
        /// <summary>Oldest pending slot, preserving submission order and preventing in-flight query overwrite.</summary>
        std::size_t ReadIndex = 0;
        /// <summary>Number of ended frames still owned by the asynchronous consumer.</summary>
        std::size_t PendingCount = 0;
        /// <summary>Slot currently being recorded, or minus one for an intentionally skipped full-ring frame.</summary>
        int RecordingSlot = -1;
        /// <summary>Tracks paired frame calls even when ring pressure skips their GPU query commands.</summary>
        bool FrameOpen = false;
        /// <summary>Tracks one open rendered-output segment and rejects overlapping timestamps.</summary>
        bool SegmentOpen = false;
    };
}
