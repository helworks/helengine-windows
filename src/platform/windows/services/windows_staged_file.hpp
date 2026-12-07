#pragma once
#include "windows_file_handle.hpp"
namespace helengine::windows {
/// Deletes only this transaction's private staging file if publication does not complete.
class WindowsStagedFile final {
public:
    /// Borrows a DELETE-capable staging handle which outlives this guard.
    explicit WindowsStagedFile(HANDLE handle):Handle(handle) {}
    /// Marks an unpublished staging file for deletion before its handle is closed.
    ~WindowsStagedFile(){if(!Published){FILE_DISPOSITION_INFO info{};info.DeleteFile=TRUE;SetFileInformationByHandle(Handle,FileDispositionInfo,&info,sizeof(info));}}
    WindowsStagedFile(const WindowsStagedFile&)=delete;
    WindowsStagedFile& operator=(const WindowsStagedFile&)=delete;
    /// Keeps the renamed complete destination after its atomic commit point.
    void Commit(){Published=true;}
private:
    /// Borrows only the transaction's private staging handle, never a preexisting destination.
    HANDLE Handle;
    /// Suppresses deletion only after successful atomic publication.
    bool Published=false;
};
}
