#pragma once
#include <objbase.h>
#include <stdexcept>

namespace helengine::windows {
/// Balances a native service's COM initialization while respecting an already initialized host apartment.
class Win32ComApartment final {
    /// Records whether this scope owes one matching CoUninitialize call.
    bool Initialized = false;
public:
    /// Initializes COM on the current UI thread, accepting a host's existing apartment model.
    Win32ComApartment() {
        HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(result) && result != RPC_E_CHANGED_MODE) throw std::runtime_error("Cannot initialize the Windows UI COM apartment.");
        Initialized = SUCCEEDED(result);
    }
    /// Releases only the initialization reference acquired by this scope.
    ~Win32ComApartment() { if (Initialized) CoUninitialize(); }
    /// Prevents copying an apartment's thread-bound initialization ownership.
    Win32ComApartment(const Win32ComApartment&) = delete;
    /// Prevents reassigning thread-bound initialization ownership.
    Win32ComApartment& operator=(const Win32ComApartment&) = delete;
};
}
