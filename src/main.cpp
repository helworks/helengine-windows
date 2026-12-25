#include <Windows.h>

#include "platform/windows/win32/win32_application.hpp"
#include "platform/windows/win32/win32_frame_harness.hpp"

/// Boots the packaged Windows player through the GUI subsystem entrypoint.
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    if (helengine::windows::Win32FrameHarness::Enabled() && !helengine::windows::Win32FrameHarness::UseDx9HiddenWindow()) {
        // Give only this thread a process-lifetime private desktop, with no permission to activate it.
        const auto name = L"HelEngineHarness-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
        HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0,
            DESKTOP_CREATEWINDOW | DESKTOP_CREATEMENU | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS, nullptr);
        if (!desktop || !SetThreadDesktop(desktop)) { return 4; }
    }
    helengine::windows::Win32Application application;
    return application.Run();
}
