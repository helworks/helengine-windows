#pragma once
#include "user_file_request.hpp"
#include <array>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace helengine::windows {
/// Bounded concurrent Win32 reads with FIFO exclusive writes. No generated C# objects cross native threads.
class UserFileWorker final {
public:
    /// Caps generic document reads at32MiB; image and descriptor callers retain their stricter request bounds.
    static constexpr int MaximumEntries=1024,MaximumReadBytes=32*1024*1024;
    /// Write limits preserve the existing 8-request/64MiB retained-memory policy.
    static constexpr int MaximumImmutableBytes=32*1024*1024,MaximumDescriptorBytes=64*1024,MaximumPreconditions=2048;
    /// Uses the same native content-identity record for every referenced immutable asset.
    using Precondition=UserFilePrecondition;
    /// Uses an explicitly configured absolute root; no implicit access to personal Documents is performed.
    explicit UserFileWorker(std::string root);
    /// Cancels outstanding requests, joins the native worker, and releases its root descriptor safely.
    ~UserFileWorker();
    /// Enqueues a bounded listing or publishes an explicit validation/backpressure error immediately.
    std::shared_ptr<UserFileRequest> BeginList(const std::string& path,int maximumEntries);
    /// Enqueues a bounded read or publishes an explicit validation/backpressure error immediately.
    std::shared_ptr<UserFileRequest> BeginRead(const std::string& path,int maximumBytes);
    /// Publishes complete immutable bytes without replacing different existing contents; validates caller length and lowercase SHA256.
    std::shared_ptr<UserFileRequest> BeginPublish(const std::string& path,const std::vector<uint8_t>& payload,const std::string& sha256,int64_t length,int maximumBytes);
    /// Replaces an existing bounded descriptor only when its SHA256 revision and every asset identity still match under one coordination.
    std::shared_ptr<UserFileRequest> BeginReplace(const std::string& path,const std::vector<uint8_t>& payload,const std::string& expectedRevision,const std::vector<Precondition>& preconditions,int maximumBytes);
    /// Returns an already-terminal native validation failure for a bridge that cannot safely copy its input.
    static std::shared_ptr<UserFileRequest> RejectWrite(UserFileNativeError error,const std::string& message);
private:
    /// Reserves shared read/write queue capacity before retaining bounded payload and precondition copies.
    std::shared_ptr<UserFileRequest> BeginWrite(const std::string& path,const std::vector<uint8_t>& payload,const std::string& sha256,int64_t length,const std::string& expectedRevision,const std::vector<Precondition>& preconditions,int maximumBytes,bool replacing);
    /// Coordinates backend publishers with a root mutex, then validates pinned files and publishes with native atomic rename.
    UserFileResult ExecuteWrite(const UserFileRequest& request);
    /// Validates the path and reserves both queue slots and retained result memory before enqueueing.
    std::shared_ptr<UserFileRequest> Begin(const std::string& path,int limit,bool listing);
    /// Processes reads concurrently within each FIFO write barrier and publishes immutable native results.
    void Run(size_t index);
    /// Performs handle-relative no-reparse traversal and a bounded native read or listing.
    UserFileResult Execute(const UserFileRequest& request);
    /// Retains only the explicitly configured UTF-8 filesystem root.
    std::string InjectedRoot;
    /// Accounts for queued, running and caller-retained native result memory.
    std::shared_ptr<UserFileRequest::Quota> Budget=std::make_shared<UserFileRequest::Quota>();
    /// Protects queue membership, active barriers and shutdown state.
    std::mutex QueueMutex;
    /// Wakes workers after enqueue, completion or shutdown.
    std::condition_variable Wake;
    /// Preserves request order across concurrent reads and exclusive write barriers.
    std::deque<std::shared_ptr<UserFileRequest>> Queue;
    /// Tracks each running request under QueueMutex so exclusive writes and shutdown cover every reader.
    std::array<std::shared_ptr<UserFileRequest>,3> Active;
    /// Stops acceptance and requests cancellation before joining workers.
    bool Stopping=false;
    /// Owns the fixed native read pool; all threads are joined before shared worker state is destroyed.
    std::array<std::thread,3> Threads;
};
}
