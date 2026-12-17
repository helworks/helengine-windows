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

        /// <summary>Latch process opt-in before console, window, audio and input initialization.</summary>
        static bool Enabled() {
            static const char* const value = std::getenv("HELENGINE_WINDOWS_HARNESS_V1");
            static const bool enabled = value && std::string_view(value) == "1";
            return enabled;
        }
    };
}
