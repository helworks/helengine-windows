#pragma once
#include "image_decode_request.hpp"
#include <functional>

namespace helengine::windows {
/// <summary>Runs WIC on one serial background thread with bounded retained work and nonblocking shutdown.</summary>
class ImageDecodeWorker final {
public:
    /// <summary>Starts a serial worker whose captured shared state outlives this wrapper.</summary>
    ImageDecodeWorker();
    /// <summary>Injects a worker-only gate for deterministic cancellation/queue tests, without changing production decoding.</summary>
    explicit ImageDecodeWorker(std::function<void()> beforeDecodeForTests);
    /// <summary>Cancels queued/running requests without joining the decode thread.</summary>
    ~ImageDecodeWorker();
    /// <summary>Copies borrowed input before return or returns an immediately failed request with a diagnostic.</summary>
    std::shared_ptr<ImageDecodeRequest> Begin(const uint8_t* bytes,size_t length,int maximumDimension,int maximumPixels);
    /// <summary>Prevents accidental shared-backend shutdown through wrapper copies.</summary>
    ImageDecodeWorker(const ImageDecodeWorker&)=delete;
    /// <summary>Prevents assignment of a live serial worker.</summary>
    ImageDecodeWorker& operator=(const ImageDecodeWorker&)=delete;
private:
    /// <summary>Owns the queue, active request, quota and shutdown flag independently of the wrapper.</summary>
    struct State;
    /// <summary>Processes one bounded request at a time and releases copied encoded bytes after decode.</summary>
    static void Run(std::shared_ptr<State> state);
    /// <summary>Retains queue state until asynchronous shutdown has drained canceled work.</summary>
    std::shared_ptr<State> Shared;
};
}
