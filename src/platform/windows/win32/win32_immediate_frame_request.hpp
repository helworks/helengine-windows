#pragma once
#include <Windows.h>
#include <mutex>
#include <stdexcept>

namespace helengine::windows {
    /// Coalesces presentation hints from IO or scene threads into one urgent shared host frame.
    class Win32ImmediateFrameRequest {
        /// Serializes requests with consumption so a concurrent request cannot lose its wakeup.
        std::mutex Gate;
        /// Remains signaled until the render thread consumes the pending request.
        HANDLE WakeEvent;
        /// Records one pending frame, independently of the number of callers.
        bool Pending = false;
        /// Creates a process-local event without changing system scheduling or persistent settings.
        Win32ImmediateFrameRequest() : WakeEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
            if (!WakeEvent) throw std::runtime_error("Cannot create immediate-frame wake event.");
        }
        /// Releases the event when the process-owned request service is destroyed.
        ~Win32ImmediateFrameRequest() { CloseHandle(WakeEvent); }
        /// Shares one request service between the engine loop and native plugin bridge.
        static Win32ImmediateFrameRequest& Instance() { static Win32ImmediateFrameRequest instance; return instance; }
    public:
        /// Prevents copying ownership of the event and mutex.
        Win32ImmediateFrameRequest(const Win32ImmediateFrameRequest&) = delete;
        /// Prevents assignment of the process-owned request service.
        Win32ImmediateFrameRequest& operator=(const Win32ImmediateFrameRequest&) = delete;
        /// Signals an urgent frame; repeated requests before consumption are coalesced.
        static void Request() {
            auto& state = Instance(); std::lock_guard<std::mutex> lock(state.Gate);
            if (state.Pending) return;
            if (!SetEvent(state.WakeEvent)) throw std::runtime_error("Cannot signal immediate-frame request.");
            state.Pending = true;
        }
        /// Borrows the event for an interruptible frame-cap or idle wait.
        static HANDLE Event() { return Instance().WakeEvent; }
        /// Tests pending urgency without consuming it before scene update and drawing.
        static bool IsPending() {
            auto& state = Instance(); std::lock_guard<std::mutex> lock(state.Gate); return state.Pending;
        }
        /// Consumes one pending presentation hint; later requests remain for the following frame.
        static bool Consume() {
            auto& state = Instance(); std::lock_guard<std::mutex> lock(state.Gate);
            if (!state.Pending) return false;
            const bool result = state.Pending;
            if (!ResetEvent(state.WakeEvent)) throw std::runtime_error("Cannot reset immediate-frame wake event.");
            state.Pending = false; return result;
        }
    };
}
