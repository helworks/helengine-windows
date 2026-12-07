#pragma once
#include "IUserFileWriteOperation.hpp"
#include "UserFileError.hpp"
#include "UserFileOperationStatus.hpp"
#include "user_file_request.hpp"
#include <thread>
namespace helengine::windows {
/// Polls a native transaction on its initiating thread; committed results remain observable after cancellation and disposal.
class WindowsUserFileWriteOperation final : public ::IUserFileWriteOperation {
public:
    /// Takes one caller-owned native request; the worker never invokes generated objects.
    explicit WindowsUserFileWriteOperation(std::shared_ptr<UserFileRequest> request);
    /// Requests cancellation without blocking or releasing resources still needed by the worker.
    ~WindowsUserFileWriteOperation() override;
    /// Returns the last polled state, including Pending until cancellation has been resolved against commit.
    ::UserFileOperationStatus get_Status() override { return Status; }
    /// Returns the completed portable error; a durability error can coexist with Committed.
    ::UserFileError get_Error() override { return Error; }
    /// Copies native diagnostic text on the caller thread.
    HeCppString get_ErrorMessage() override { return Message; }
    /// Reports successful atomic publication even after a racing cancellation.
    bool get_Committed() override { return Committed; }
    /// Returns the committed complete-content SHA256, or empty when no publication occurred.
    HeCppString get_Revision() override { return Revision; }
    /// Polls readiness without waiting or filesystem calls.
    void Advance() override;
    /// Requests cancellation; completion determines whether commit or cancellation won.
    void Cancel() override;
    /// Releases completed native resources and preserves the last terminal result; pending work must still be polled to resolve a racing commit.
    void Dispose() override;
private:
    /// Rejects consumption from a thread other than the initiating thread.
    void CheckThread() const;
    /// Retains native completion until a racing commit is resolved.
    std::shared_ptr<UserFileRequest> Request;
    /// Identifies the only permitted operation consumer thread.
    std::thread::id OwnerThread;
    /// Stores the last explicitly polled native lifecycle result.
    ::UserFileOperationStatus Status=::UserFileOperationStatus::Pending;
    /// Preserves a portable failure even when atomic publication committed.
    ::UserFileError Error=::UserFileError::None;
    /// Owns the terminal diagnostic on the initiating thread.
    HeCppString Message;
    /// Owns the complete-content hash of a committed publication.
    HeCppString Revision;
    /// Records the actual commit point independently of late cancellation.
    bool Committed=false;
};
}
