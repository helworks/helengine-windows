#pragma once

#include <cstdlib>
#include <set>
#include <string_view>

namespace helengine::windows {
    /// <summary>Input owned by the render thread for the lifetime of one controlled player.</summary>
    class Win32FrameHarness {
    public:
        /// <summary>Virtual engine key codes held until explicitly released.</summary>
        inline static std::set<int> HeldKeys;
        /// <summary>Virtual pointer in primary back-buffer pixels, independent of Windows cursor coordinates.</summary>
        inline static int X = 0, Y = 0;
        /// <summary>Primary virtual pointer button sampled by the next engine update.</summary>
        inline static bool Down = false;
        /// <summary>Only the private, opt-in frame observer needs a witness after each Core update.</summary>
        inline static bool ObserveUpdates = false;
        /// <summary>Return site in RenderFrame after Core::Update, reset before each draw.</summary>
        inline static void* UpdatePc = nullptr;

        /// <summary>Record the actual host instruction address reached after the engine tick.</summary>
        static void ObserveUpdate();

        /// <summary>Allows only the explicitly requested DX9 inspection window to stay on its initial desktop.</summary>
        static bool UseDx9HiddenWindow() {
#if defined(HELENGINE_WINDOWS_DIRECTX9)
            const char* request = std::getenv("HELENGINE_WINDOWS_HARNESS_DX9_HIDDEN_WINDOW");
            const char* binary = std::getenv("HELENGINE_BINARY_STDIO");
            return Enabled() && request && std::string_view(request) == "1" && binary && std::string_view(binary) == "1";
#else
            return false;
#endif
        }

        /// <summary>Latch process opt-in before console, window, audio and input initialization.</summary>
        static bool Enabled() {
            static const char* const value = std::getenv("HELENGINE_WINDOWS_HARNESS_V1");
            static const bool enabled = value && std::string_view(value) == "1";
            return enabled;
        }
    };
}
