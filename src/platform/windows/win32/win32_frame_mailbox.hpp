#pragma once

#include <vector>
#include <Windows.h>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace helengine::windows {
    /// <summary>One writer alternates two resolved BGRA slots. The debugger can freeze the writer at any instruction.</summary>
    class Win32FrameMailbox {
        /// <summary>Maximum BGRA payload for the harness's fixed 1280 by 720 target.</summary>
        static constexpr size_t Capacity = 1280 * 720 * 4;
        /// <summary>Six little-endian 64-bit fields matching windows_frame_reader.py, then tightly packed pixels.</summary>
        static constexpr size_t Stride = 48 + Capacity;
        /// <summary>Aligned frame number followed by two slots. Zero means no draw has completed.</summary>
        unsigned char* View = nullptr;

    public:
        /// <summary>Only an inherited anonymous section is needed. Close the handle as soon as the view owns it.</summary>
        Win32FrameMailbox() {
            const char* value = std::getenv("HELENGINE_WINDOWS_FRAME_SECTION_V1");
            if (!value) { return; }
            uintptr_t raw = 0;
            const char* end = value + std::strlen(value);
            auto result = std::from_chars(value, end, raw);
            if (result.ec != std::errc() || result.ptr != end || !raw) {
                throw std::runtime_error("Invalid harness frame handle.");
            }
            HANDLE section = reinterpret_cast<HANDLE>(raw);
            View = static_cast<unsigned char*>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, 8 + 2 * Stride));
            if (!View) { throw std::runtime_error("Cannot map the inherited harness frame section."); }
            CloseHandle(section);
        }

        /// <summary>Release this view only, leaving the reader's last published frame intact.</summary>
        ~Win32FrameMailbox() {
            if (View) { UnmapViewOfFile(View); }
        }

        /// <summary>Prevent duplicate ownership of the process-local mapping.</summary>
        Win32FrameMailbox(const Win32FrameMailbox&) = delete;
        /// <summary>Keep the section bound to the same player throughout the launch.</summary>
        Win32FrameMailbox& operator=(const Win32FrameMailbox&) = delete;

        /// <summary>Ordinary launches and command-only sessions pay no GPU readback cost.</summary>
        bool Enabled() const { return View != nullptr; }

        /// <summary>Commit metadata and the internal back buffer before acknowledging the step or polling another command.</summary>
        void Publish(const std::vector<uint8_t>& pixels, int width, int height, uint64_t frame, double seconds, const void* pc) {
            if (width != 1280 || height != 720 || pixels.size() != Capacity) {
                throw std::runtime_error("Unexpected harness frame geometry.");
            }
            unsigned char* slot = View + 8 + (frame & 1) * Stride;
            std::memcpy(slot + 48, pixels.data(), Capacity);
            LARGE_INTEGER frequency, now;
            QueryPerformanceFrequency(&frequency);
            QueryPerformanceCounter(&now);
            uint64_t header[] = {frame, static_cast<uint64_t>(now.QuadPart), static_cast<uint64_t>(frequency.QuadPart),
                                 0, reinterpret_cast<uintptr_t>(pc), GetCurrentThreadId()};
            std::memcpy(&header[3], &seconds, sizeof(seconds));
            std::memcpy(slot, header, sizeof(header));
            InterlockedExchange64(reinterpret_cast<volatile LONG64*>(View), static_cast<LONG64>(frame));
        }
    };
}
