#include "directx9_bootstrap.hpp"
#include <cstdio>
#include <stdexcept>

namespace helengine::windows {
    void DirectX9Bootstrap::Check(HRESULT result, const char* operation) {
        if (FAILED(result)) {
            char message[512];
            std::snprintf(message, sizeof(message), "%s failed (HRESULT 0x%08lX)", operation, static_cast<unsigned long>(result));
            throw std::runtime_error(message);
        }
    }
    DirectX9Bootstrap::DirectX9Bootstrap(HWND window, int width, int height) {
        if (!window || width <= 0 || height <= 0) throw std::invalid_argument("DX9 requires a window and positive client dimensions.");
        Api.Attach(Direct3DCreate9(D3D_SDK_VERSION));
        if (!Api) throw std::runtime_error("Direct3DCreate9 failed.");
        Parameters.Windowed = TRUE;
        Parameters.hDeviceWindow = window;
        Parameters.BackBufferWidth = width;
        Parameters.BackBufferHeight = height;
        Parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
        Parameters.BackBufferCount = 1;
        Parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
        Parameters.EnableAutoDepthStencil = TRUE;
        Parameters.AutoDepthStencilFormat = D3DFMT_D24S8;
        Parameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
        const auto requested = Parameters;
        const HRESULT created = Api->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
            D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
            &Parameters, Device.GetAddressOf());
        if (FAILED(created)) {
            D3DDISPLAYMODE mode{};
            const HRESULT display = Api->GetAdapterDisplayMode(D3DADAPTER_DEFAULT, &mode);
            RECT client{};
            const BOOL clientValid = GetClientRect(window, &client);
            char detail[360];
            std::snprintf(detail, sizeof(detail),
                "IDirect3D9::CreateDevice (request=%ux%u, client=%ldx%ld, valid=%d, currentThread=%d, "
                "windowed=%d, format=%d, depth=%d, swap=%d, interval=%08x, display=%ux%u:%d, modeQuery=%08lX)",
                requested.BackBufferWidth, requested.BackBufferHeight, client.right, client.bottom, int(clientValid),
                int(GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId()), int(requested.Windowed),
                int(requested.BackBufferFormat), int(requested.AutoDepthStencilFormat), int(requested.SwapEffect),
                requested.PresentationInterval, mode.Width, mode.Height, int(mode.Format), static_cast<unsigned long>(display));
            Check(created, detail);
        }
        D3DCAPS9 caps{};
        Check(Device->GetDeviceCaps(&caps), "GetDeviceCaps");
        if (caps.VertexShaderVersion < D3DVS_VERSION(3,0) || caps.PixelShaderVersion < D3DPS_VERSION(3,0))
            throw std::runtime_error("DX9 renderer requires Shader Model 3.0.");
    }
    DirectX9Bootstrap::~DirectX9Bootstrap() = default;
    bool DirectX9Bootstrap::Begin() {
        if (SceneOpen) throw std::logic_error("DX9 Begin called with an open scene.");
        const HRESULT state = Device->TestCooperativeLevel();
        if (state == D3DERR_DEVICELOST) return false;
        if (state == D3DERR_DEVICENOTRESET) Reset();
        else Check(state, "TestCooperativeLevel");
        Check(Device->BeginScene(), "BeginScene");
        SceneOpen = true;
        return true;
    }
    void DirectX9Bootstrap::End(bool present) {
        if (!SceneOpen) throw std::logic_error("DX9 End called without Begin.");
        SceneOpen = false;
        Check(Device->EndScene(), "EndScene");
        if (present) {
            const HRESULT result = Device->Present(nullptr, nullptr, nullptr, nullptr);
            if (result != D3DERR_DEVICELOST) Check(result, "Present");
        }
    }
    void DirectX9Bootstrap::Reset() {
        if (SceneOpen) throw std::logic_error("Cannot reset DX9 during a scene.");
        Check(Device->Reset(&Parameters), "Reset (release renderer default-pool resources before resize)");
        ++ResetGeneration;
    }
    void DirectX9Bootstrap::Resize(int width, int height) {
        if (width <= 0 || height <= 0) throw std::invalid_argument("DX9 resize requires positive dimensions.");
        Parameters.BackBufferWidth = width;
        Parameters.BackBufferHeight = height;
        Reset();
    }
    void DirectX9Bootstrap::ReadBackbuffer(IDirect3DSurface9* destination) {
        if (!destination || SceneOpen) throw std::invalid_argument("DX9 readback requires a destination after EndScene.");
        Microsoft::WRL::ComPtr<IDirect3DSurface9> source;
        Check(Device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, source.GetAddressOf()), "GetBackBuffer");
        Check(Device->GetRenderTargetData(source.Get(), destination), "GetRenderTargetData");
    }
}
