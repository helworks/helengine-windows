#pragma once
#include "IUserFileWriteBackend.hpp"
#include "UserFilePrecondition.hpp"
#include "runtime/array.hpp"
#include "user_file_worker.hpp"
namespace helengine::windows {
/// Optional generated write bridge; separate construction leaves existing read-only hosts source-compatible.
class WindowsUserFileWriteBackend final : public ::IUserFileWriteBackend {
public:
    /// Requires explicit root configuration or an existing read worker.
    WindowsUserFileWriteBackend()=delete;
    /// Owns a bounded worker pool confined to the supplied absolute UTF-8 root.
    explicit WindowsUserFileWriteBackend(std::string root):OwnedWorker(std::make_unique<UserFileWorker>(std::move(root))),Worker(OwnedWorker.get()) {}
    /// Borrows the read backend's existing worker without creating another worker or thread; that owner outlives every operation.
    explicit WindowsUserFileWriteBackend(UserFileWorker& worker):Worker(&worker) {}
    /// Cancels outstanding native work and joins the worker safely.
    ~WindowsUserFileWriteBackend() override=default;
    /// Copies a bounded payload before returning a caller-owned immutable publication operation.
    ::IUserFileWriteOperation* BeginPublish(HeCppString path,Array<uint8_t>* payload,HeCppString sha256,int64_t length,int32_t maximumBytes) override;
    /// Copies a bounded descriptor and explicit asset identities before beginning a coordinated content CAS.
    ::IUserFileWriteOperation* BeginReplace(HeCppString path,Array<uint8_t>* descriptor,HeCppString revision,Array<::UserFilePrecondition*>* preconditions,int32_t maximumBytes) override;
private:
    /// Owns the worker for explicitly configured standalone callers; remains empty when borrowing the read worker.
    std::unique_ptr<UserFileWorker> OwnedWorker;
    /// Borrows either OwnedWorker or the explicitly supplied read backend worker.
    UserFileWorker* Worker;
};
}
