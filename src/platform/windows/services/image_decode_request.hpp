#pragma once
#include "image_decode_result.hpp"
#include <atomic>
#include <memory>
#include <mutex>

namespace helengine::windows {
class ImageDecodeWorker;
/// <summary>Shares cancellation and completion independently from generated operation and backend lifetimes.</summary>
class ImageDecodeRequest final {
public:
    /// <summary>Releases the retained reservation only when the worker and caller both release the request.</summary>
    ~ImageDecodeRequest();
    /// <summary>Invalidates completed pixels and prevents a running decode from publishing; never waits for WIC.</summary>
    void Cancel() noexcept;
    /// <summary>Tests completion without acquiring the publication mutex or waiting for decoding.</summary>
    bool IsReady() const noexcept { return Ready.load(std::memory_order_acquire); }
    /// <summary>Tests whether any current or future result has been invalidated.</summary>
    bool IsCanceled() const noexcept { return Canceled.load(std::memory_order_acquire); }
    /// <summary>Moves completed native pixels into the initiating thread; incomplete requests are a caller error.</summary>
    ImageDecodeResult TakeResult();
private:
    friend class ImageDecodeWorker;
    /// <summary>Tracks reservations across backend teardown and completed caller-held requests.</summary>
    struct Quota final {
        /// Tracks encoded bytes and bounded output/handoff reservations.
        std::atomic<size_t> Bytes{0};
        /// Tracks queued, running and caller-retained requests.
        std::atomic<size_t> Count{0};
    };
    /// <summary>Creates an initially pending native request.</summary>
    ImageDecodeRequest()=default;
    /// <summary>Publishes only if uncanceled, then exposes readiness with release ordering.</summary>
    void Publish(ImageDecodeResult result);
    /// <summary>Serializes the short native-result move and cancellation, never the decode itself.</summary>
    std::mutex Mutex;
    /// <summary>Exposes cancellation/readiness without transferring pixel ownership.</summary>
    std::atomic<bool> Canceled{false};
    /// Publishes native completion with release/acquire ordering.
    std::atomic<bool> Ready{false};
    /// <summary>Owns the worker completion until the UI thread consumes it.</summary>
    ImageDecodeResult Value;
    /// <summary>Retains quota accounting independently of backend lifetime.</summary>
    std::shared_ptr<Quota> Budget;
    /// <summary>Includes encoded data and three bounded RGBA buffers during handoff.</summary>
    size_t ReservedBytes=0;
};
}
