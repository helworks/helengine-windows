#pragma once
#include "IUserFileBackend.hpp"
#include "user_file_worker.hpp"

namespace helengine::windows {
/// Host-owned generated interface bridge; its worker retains only native data and never calls generated C# code.
class WindowsUserFileBackend final : public ::IUserFileBackend {
public:
    /// Requires an explicit filesystem root rather than implicitly exposing personal Documents.
    WindowsUserFileBackend()=delete;
    /// Starts bounded native workers confined to the explicitly configured absolute UTF-8 root.
    explicit WindowsUserFileBackend(std::string root):Worker(std::move(root)) {}
    /// Borrows the existing serial worker for an optional writer whose lifetime must be nested inside this backend.
    UserFileWorker& WorkerForWrites() { return Worker; }
    /// Cancels and joins the worker before the host releases any native storage resources.
    ~WindowsUserFileBackend() override=default;
    /// Transfers ownership of a bounded listing operation to the generated caller.
    ::IUserFileOperation* BeginList(HeCppString relativePath,int32_t maximumEntries) override;
    /// Transfers ownership of a bounded read operation to the generated caller.
    ::IUserFileOperation* BeginRead(HeCppString relativePath,int32_t maximumBytes) override;
private:
    /// Owns the bounded native worker pool shared with the optional write bridge.
    UserFileWorker Worker;
};
}
