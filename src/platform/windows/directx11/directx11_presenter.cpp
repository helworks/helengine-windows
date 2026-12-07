#include "platform/windows/directx11/directx11_presenter.hpp"

#include "platform/windows/directx11/directx11_bootstrap.hpp"
#include "platform/windows/runtime/windows_tracy_profiler.hpp"

namespace helengine::windows {
    /// Creates a presenter bound to one DirectX11 bootstrap.
    DirectX11Presenter::DirectX11Presenter(DirectX11Bootstrap& bootstrap)
        : Bootstrap(bootstrap) {
            wchar_t benchmark[2]{};
            if (GetEnvironmentVariableW(L"HELENGINE_BENCHMARK_UNCAPPED", benchmark, 2) == 1 && benchmark[0] == L'1') { SyncInterval = 0; }
    }

    /// Releases the presenter without owning the bootstrap resources.
    DirectX11Presenter::~DirectX11Presenter() = default;

    /// Presents the current swap-chain back buffer and returns the Present HRESULT. The default player path
    /// ignores it; --frames runs count failures for the host fingerprint.
    HRESULT DirectX11Presenter::RenderFrame(bool immediate) {
        HELENGINE_TRACY_ZONE_N("D3D11.Present");
        const UINT interval = immediate ? 0 : SyncInterval;
        HELENGINE_TRACY_PLOT("Render.PresentSyncInterval", static_cast<double>(interval));
        HELENGINE_TRACY_GPU_ZONE_N("D3D11.Present");
        // The uncapped override also requests interval zero; use the swap chain's advertised tearing
        // support for that path, not only for a one-shot immediate-frame request.
        return Bootstrap.GetSwapChain()->Present(interval, interval == 0 ? Bootstrap.GetImmediatePresentFlags() : 0);
    }
    /// Presents an additional view without pacing the shared simulation a second time.
    HRESULT DirectX11Presenter::RenderFrameWithoutWait(bool immediate) {
        HELENGINE_TRACY_ZONE_N("D3D11.PresentSecondary");
        return Bootstrap.GetSwapChain()->Present(0, (immediate || SyncInterval == 0) ? Bootstrap.GetImmediatePresentFlags() : 0);
    }

}
