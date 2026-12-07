#pragma once
#include "user_file_types.hpp"
#include "user_file_precondition.hpp"
#include <atomic>
#include <memory>
#include <functional>
#include <mutex>

namespace helengine::windows {
class UserFileWorker;
/// Owns native request state independently from the generated adapter; write commit results survive late cancellation.
class UserFileRequest final {
public:
    /// Retains a shared quota reservation until both the worker and caller have released this request.
    struct Quota {
        /// Counts accepted requests including terminal results retained by callers.
        std::atomic<size_t> Count{0};
        /// Counts reserved native payload and result bytes across those requests.
        std::atomic<size_t> Bytes{0};
    };
    /// Releases the retained-result reservation after the final reference disappears.
    ~UserFileRequest();
    /// Polls a release/acquire publication bit without locks, waits, allocation, or filesystem access.
    bool IsReady() const noexcept { return Ready.load(std::memory_order_acquire); }
    /// Reports cancellation independently of completion, including cancellation after successful publication.
    bool IsCanceled() const noexcept { return Canceled.load(std::memory_order_acquire); }
    /// Permanently marks this request canceled; the worker checks this flag between bounded reads.
    void Cancel() noexcept;
    /// Borrows the immutable result after IsReady; reading an unfinished result is a caller error.
    const UserFileResult& Result() const;
private:
    friend class UserFileWorker;
    /// Creates one native-only request; only accepted requests acquire a quota reservation.
    UserFileRequest(std::string path,int limit,bool listing):Path(std::move(path)),Limit(limit),Listing(listing) {}
    /// Atomically decides commit versus cancellation without holding a caller-visible lock across any filesystem work.
    bool TryBeginCommit() const noexcept;
    /// Publishes one complete result; no later worker writes are permitted.
    void Publish(UserFileResult result);
    /// Installs or removes the optional immediate native cancellation hook without invoking generated objects.
    void SetCancellationHandler(std::function<void()> handler) const;
    /// Stores a validated canonical root-relative UTF-8 path.
    std::string Path;
    /// Bounds entries for listings or bytes for binary operations.
    int Limit;
    /// Selects directory metadata enumeration instead of binary file reading.
    bool Listing;
    /// Write-only native values are copied after a queue reservation; no generated objects cross the worker boundary.
    bool Writing=false;
    /// Selects descriptor CAS instead of immutable publication.
    bool Replacing=false;
    /// Owns copied write bytes without retaining generated arrays.
    std::vector<uint8_t> Payload;
    /// Stores the caller-supplied identity of immutable publication bytes.
    std::string PayloadSha256;
    /// Stores the complete previous descriptor identity required for replacement.
    std::string ExpectedRevision;
    /// Stores the explicit immutable payload length checked before copying.
    int64_t PayloadLength=0;
    /// Owns the bounded list of referenced immutable content identities.
    std::vector<UserFilePrecondition> Preconditions;
    /// Cancellation and commit compete at one atomic decision; a winning commit still reports its actual filesystem result.
    enum class WriteDecision { Open,Canceled,CommitStarted };
    /// Atomically determines whether cancellation or publication owns the commit decision.
    mutable std::atomic<WriteDecision> Decision{WriteDecision::Open};
    /// Publishes immutable native completion with release/acquire ordering.
    std::atomic<bool> Ready{false};
    /// Records explicit cancellation without waiting for native I/O.
    std::atomic<bool> Canceled{false};
    /// Owns complete native success data or a failure with empty containers.
    UserFileResult Value;
    /// Keeps service-wide accounting alive through backend destruction.
    std::shared_ptr<Quota> Reservation;
    /// Releases this exact request reservation when its final owner disappears.
    size_t ReservedBytes=0;
    /// Serializes only cancellation callback replacement and invocation.
    mutable std::mutex CancellationMutex;
    /// Borrows no generated objects; optional native integrations can install a short cancellation signal.
    mutable std::function<void()> CancellationHandler;
};
}
