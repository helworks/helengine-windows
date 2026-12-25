#pragma once
#include <Windows.h>
#include <d3d9.h>
#include <wrl/client.h>

namespace helengine::windows {
    /// Owns the native Direct3D 9 device used by the generated Core rendering managers.
    class DirectX9Bootstrap {
    public:
        /// Creates a windowed hardware device; failures are returned as diagnostic exceptions.
        DirectX9Bootstrap(HWND window, int width, int height);
        /// Releases the window's native graphics resources.
        ~DirectX9Bootstrap();
        /// Opens a scene; false means the lost device is still unavailable.
        bool Begin();
        /// Closes a scene and optionally presents it without advancing simulation.
        void End(bool present);
        /// Resizes the same device after all default-pool renderer resources were released.
        void Resize(int width, int height);
        /// Returns the borrowed device shared by the two Core managers.
        IDirect3DDevice9* GetDevice() const { return Device.Get(); }
        /// Returns the configured backbuffer width.
        int GetWidth() const { return Parameters.BackBufferWidth; }
        /// Returns the configured backbuffer height.
        int GetHeight() const { return Parameters.BackBufferHeight; }
        /// Copies the completed backbuffer to caller-owned system memory, after End(false).
        void ReadBackbuffer(IDirect3DSurface9* destination);
        /// Reports device recreation so renderer-owned default-pool resources can be rebuilt.
        unsigned GetResetGeneration() const { return ResetGeneration; }
        /// Throws with the original HRESULT and operation when a native call fails.
        static void Check(HRESULT result, const char* operation);
    private:
        /// Resets presentation resources only when Direct3D permits it.
        void Reset();
        /// Owns the system D3D9 API entry point.
        Microsoft::WRL::ComPtr<IDirect3D9> Api;
        /// Owns the native graphics device.
        Microsoft::WRL::ComPtr<IDirect3DDevice9> Device;
        /// Retains presentation settings across resets.
        D3DPRESENT_PARAMETERS Parameters{};
        /// Counts successful resets without conflating them with frames.
        unsigned ResetGeneration = 0;
        /// Rejects invalid nested Begin/End calls.
        bool SceneOpen = false;
    };
}
