#pragma once

#include <Windows.h>

#include <string>
#include <vector>
#include <cstdint>

namespace helengine::windows {
    class DirectX11Bootstrap;

    /// Reads the resolved primary swap-chain output on demand for CLI and debug-session captures.
    class DirectX11BackBufferCapture {
    public:
        /// Creates a capture helper bound to the bootstrap that owns the device, context and swap chain.
        explicit DirectX11BackBufferCapture(DirectX11Bootstrap& bootstrap);

        /// Copies the back buffer through a CPU-readable staging texture and writes it as a top-down 32-bit BMP to path.
        /// BGRA8 is copied unchanged; RGBA16F scRGB is normalized to current SDR white, clamped, sRGB encoded and
        /// premultiplied again while preserving alpha. Throws on failed DirectX calls, unsupported formats or invalid pixels.
        void CaptureToBmp(const std::wstring& path);

        /// Returns tightly packed top-down SDR pixels and their actual staging dimensions.
        std::vector<uint8_t> ReadBgra(int& width, int& height);

    private:
        /// Throws std::runtime_error carrying the operation name and the failing HRESULT in hexadecimal.
        static void ThrowIfFailed(HRESULT result, const char* operation);

        /// Stores the DirectX11 bootstrap whose back buffer is captured; not owned.
        DirectX11Bootstrap& Bootstrap;
    };
}
