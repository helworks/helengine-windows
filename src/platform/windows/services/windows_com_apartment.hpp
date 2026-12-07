#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
namespace helengine::windows {
/// Owns one multithreaded COM apartment initialization on its constructing native worker thread.
class WindowsComApartment final {
public:
    /// Initializes COM independently from any app/UI-thread apartment.
    WindowsComApartment():Status(CoInitializeEx(nullptr,COINIT_MULTITHREADED)) {}
    /// Balances only successful initialization, including an existing compatible apartment.
    ~WindowsComApartment(){if(SUCCEEDED(Status))CoUninitialize();}
    WindowsComApartment(const WindowsComApartment&)=delete;
    WindowsComApartment& operator=(const WindowsComApartment&)=delete;
    /// Reports apartment initialization failure before any WIC objects are created.
    bool Failed() const {return FAILED(Status);}
private:
    /// Retains the exact initialization status for balanced teardown and explicit decode failure.
    HRESULT Status;
};
}
