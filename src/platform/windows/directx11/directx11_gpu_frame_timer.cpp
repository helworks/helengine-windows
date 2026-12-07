#include "platform/windows/directx11/directx11_gpu_frame_timer.hpp"

#include <cmath>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace helengine::windows {
    /// <summary>Ends active native query ownership before releasing the timer's resources.</summary>
    DirectX11GpuFrameTimer::~DirectX11GpuFrameTimer() { Reset(); }

    /// <summary>Includes the failing operation and HRESULT in every native query failure.</summary>
    void DirectX11GpuFrameTimer::Check(HRESULT result, const char* operation) {
        if (FAILED(result)) {
            std::ostringstream message;
            message << "GPU frame timer: " << operation << " failed with HRESULT 0x" << std::hex << static_cast<unsigned long>(result) << '.';
            throw std::runtime_error(message.str());
        }
    }

    /// <summary>Constructs a complete bounded ring and verifies that the supplied immediate context belongs to the supplied device.</summary>
    void DirectX11GpuFrameTimer::Initialize(ID3D11Device* device, ID3D11DeviceContext* context) {
        if (!device || !context || context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) {
            throw std::invalid_argument("GPU frame timer requires a device and its immediate context.");
        }
        Microsoft::WRL::ComPtr<ID3D11Device> owner;
        context->GetDevice(owner.GetAddressOf());
        if (owner.Get() != device) { throw std::invalid_argument("GPU frame timer context belongs to a different device."); }

        decltype(DisjointQueries) disjoint;
        decltype(TimestampQueries) timestamps;
        D3D11_QUERY_DESC description{};
        for (std::size_t slot = 0; slot < RingSize; ++slot) {
            description.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
            Check(device->CreateQuery(&description, disjoint[slot].GetAddressOf()), "CreateQuery(TIMESTAMP_DISJOINT)");
            description.Query = D3D11_QUERY_TIMESTAMP;
            for (auto& timestamp : timestamps[slot]) {
                Check(device->CreateQuery(&description, timestamp.GetAddressOf()), "CreateQuery(TIMESTAMP)");
            }
        }
        Reset();
        Context = context;
        DisjointQueries = std::move(disjoint);
        TimestampQueries = std::move(timestamps);
    }

    /// <summary>Closes any outstanding interval, drops pending results, and releases interfaces without ever waiting or flushing.</summary>
    void DirectX11GpuFrameTimer::Reset() {
        if (Context && FrameOpen && RecordingSlot >= 0) {
            const auto slot = static_cast<std::size_t>(RecordingSlot);
            if (SegmentOpen && !DiscardedFrames[slot]) {
                Context->End(TimestampQueries[slot][RecordedSegments[slot] * 2 + 1].Get());
            }
            Context->End(DisjointQueries[slot].Get());
        }
        FrameOpen = false;
        SegmentOpen = false;
        RecordingSlot = -1;
        WriteIndex = 0;
        ReadIndex = 0;
        PendingCount = 0;
        RecordedSegments.fill(0);
        DiscardedFrames.fill(false);
        for (auto& query : DisjointQueries) { query.Reset(); }
        for (auto& frame : TimestampQueries) { for (auto& query : frame) { query.Reset(); } }
        Context.Reset();
    }

    /// <summary>Claims only a free ring slot, leaving every pending native query owned by the consumer until completion.</summary>
    bool DirectX11GpuFrameTimer::BeginFrame() {
        if (!Context) { throw std::logic_error("GPU frame timer has not been initialized."); }
        if (FrameOpen) { throw std::logic_error("GPU frame timer frame is already open."); }
        FrameOpen = true;
        SegmentOpen = false;
        if (PendingCount == RingSize) { RecordingSlot = -1; return false; }
        RecordingSlot = static_cast<int>(WriteIndex);
        RecordedSegments[WriteIndex] = 0;
        DiscardedFrames[WriteIndex] = false;
        Context->Begin(DisjointQueries[WriteIndex].Get());
        return true;
    }

    /// <summary>Records one GPU start timestamp; an excessive output count explicitly discards the entire shared-frame result.</summary>
    void DirectX11GpuFrameTimer::BeginSegment() {
        if (!FrameOpen || SegmentOpen) { throw std::logic_error("GPU frame timer segment requires an open frame and no overlapping segment."); }
        SegmentOpen = true;
        if (RecordingSlot < 0) { return; }
        const auto slot = static_cast<std::size_t>(RecordingSlot);
        if (DiscardedFrames[slot]) { return; }
        if (RecordedSegments[slot] == MaximumSegments) { DiscardedFrames[slot] = true; return; }
        Context->End(TimestampQueries[slot][RecordedSegments[slot] * 2].Get());
    }

    /// <summary>Places the matching end timestamp before presentation so VSync gaps cannot enter the summed GPU duration.</summary>
    void DirectX11GpuFrameTimer::EndSegment() {
        if (!FrameOpen || !SegmentOpen) { throw std::logic_error("GPU frame timer has no open segment to end."); }
        SegmentOpen = false;
        if (RecordingSlot < 0) { return; }
        const auto slot = static_cast<std::size_t>(RecordingSlot);
        if (DiscardedFrames[slot]) { return; }
        Context->End(TimestampQueries[slot][RecordedSegments[slot] * 2 + 1].Get());
        ++RecordedSegments[slot];
    }

    /// <summary>Queues a fully ended disjoint interval, retaining invalid samples until their GPU query ownership is safely released.</summary>
    void DirectX11GpuFrameTimer::EndFrame() {
        if (!FrameOpen || SegmentOpen) { throw std::logic_error("GPU frame timer frame must be open with all segments ended."); }
        FrameOpen = false;
        if (RecordingSlot < 0) { return; }
        const auto slot = static_cast<std::size_t>(RecordingSlot);
        if (RecordedSegments[slot] == 0) { DiscardedFrames[slot] = true; }
        Context->End(DisjointQueries[slot].Get());
        RecordingSlot = -1;
        WriteIndex = (WriteIndex + 1) % RingSize;
        ++PendingCount;
    }

    /// <summary>Invalidates timing history without discarding native query ownership, flushing or blocking.</summary>
    void DirectX11GpuFrameTimer::DiscardPendingSamples() {
        for (std::size_t offset = 0; offset < PendingCount; ++offset) {
            DiscardedFrames[(ReadIndex + offset) % RingSize] = true;
        }
        if (RecordingSlot >= 0) {
            DiscardedFrames[static_cast<std::size_t>(RecordingSlot)] = true;
        }
    }

    /// <summary>Polls each completed frame at most once per call, retaining unavailable results and never issuing Flush or a blocking wait.</summary>
    bool DirectX11GpuFrameTimer::TryGetMilliseconds(double& milliseconds) {
        if (!Context) { throw std::logic_error("GPU frame timer has not been initialized."); }
        bool found = false;
        while (PendingCount > 0) {
            const auto slot = ReadIndex;
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
            HRESULT result = Context->GetData(DisjointQueries[slot].Get(), &disjoint, sizeof(disjoint), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (result == S_FALSE) { break; }
            Check(result, "GetData(TIMESTAMP_DISJOINT)");
            bool valid = !DiscardedFrames[slot] && !disjoint.Disjoint && disjoint.Frequency != 0;
            bool unavailable = false;
            double total = 0.0;
            if (valid) {
                for (std::size_t segment = 0; segment < RecordedSegments[slot]; ++segment) {
                    UINT64 begin = 0;
                    UINT64 end = 0;
                    result = Context->GetData(TimestampQueries[slot][segment * 2].Get(), &begin, sizeof(begin), D3D11_ASYNC_GETDATA_DONOTFLUSH);
                    if (result == S_FALSE) { unavailable = true; break; }
                    Check(result, "GetData(segment begin)");
                    result = Context->GetData(TimestampQueries[slot][segment * 2 + 1].Get(), &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH);
                    if (result == S_FALSE) { unavailable = true; break; }
                    Check(result, "GetData(segment end)");
                    if (end < begin) { valid = false; break; }
                    total += static_cast<double>(end - begin) * (1000.0 / static_cast<double>(disjoint.Frequency));
                }
            }
            if (unavailable) { break; }
            if (valid && std::isfinite(total) && total > 0.0) { milliseconds = total; found = true; }
            ReadIndex = (ReadIndex + 1) % RingSize;
            --PendingCount;
        }
        return found;
    }
}
