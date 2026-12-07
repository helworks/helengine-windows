#pragma once
#include "windows_file_handle.hpp"
namespace helengine::windows {
/// Releases an acquired cooperative filesystem transaction mutex on every return or exception path.
class WindowsMutexLock final {
public:
    /// Borrows a mutex which has already been acquired by the current worker thread.
    explicit WindowsMutexLock(HANDLE handle):Handle(handle) {}
    /// Releases exactly this thread's acquisition without closing the caller-owned mutex.
    ~WindowsMutexLock(){ReleaseMutex(Handle);}
    WindowsMutexLock(const WindowsMutexLock&)=delete;
    WindowsMutexLock& operator=(const WindowsMutexLock&)=delete;
private:
    /// Borrows the kernel mutex for this lexical transaction scope.
    HANDLE Handle;
};
}
