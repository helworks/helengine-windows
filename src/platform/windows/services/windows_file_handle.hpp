#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <utility>
namespace helengine::windows {
/// Owns one Win32 handle, with move-only transfer and unconditional close on every exit path.
class WindowsFileHandle final {
public:
    /// Takes ownership of an optional handle, using INVALID_HANDLE_VALUE as the empty state.
    explicit WindowsFileHandle(HANDLE value=INVALID_HANDLE_VALUE):Value(value) {}
    /// Closes a valid handle exactly once.
    ~WindowsFileHandle() {if(Value!=INVALID_HANDLE_VALUE&&Value!=nullptr) CloseHandle(Value);}
    /// Transfers ownership without duplicating the underlying kernel object.
    WindowsFileHandle(WindowsFileHandle&& other) noexcept:Value(std::exchange(other.Value,INVALID_HANDLE_VALUE)) {}
    WindowsFileHandle(const WindowsFileHandle&)=delete;
    WindowsFileHandle& operator=(const WindowsFileHandle&)=delete;
    /// Borrows the native handle for synchronous Win32 calls.
    HANDLE Get() const {return Value;}
    /// Reports whether kernel acquisition succeeded.
    bool Valid() const {return Value!=INVALID_HANDLE_VALUE&&Value!=nullptr;}
private:
    /// Owns the kernel handle until move or destruction.
    HANDLE Value;
};
}
