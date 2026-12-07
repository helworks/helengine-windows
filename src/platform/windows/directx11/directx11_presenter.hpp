#pragma once

#include <Windows.h>

namespace helengine::windows {
    class DirectX11Bootstrap;

    /// Owns the minimal clear-and-present path for the first Windows DirectX11 host slice.
    class DirectX11Presenter {
    public:
        /// Creates a presenter bound to one DirectX11 bootstrap.
        explicit DirectX11Presenter(DirectX11Bootstrap& bootstrap);

        /// Releases the presenter without owning the bootstrap resources.
        ~DirectX11Presenter();

        /// Presents with the configured VSync, or interval zero for this call only when immediate is requested. The default player path
        /// ignores it; --frames runs count failures for the host fingerprint.
        HRESULT RenderFrame(bool immediate = false);

        /// Presents another window in the same host frame without adding a second vertical-sync wait.
        HRESULT RenderFrameWithoutWait(bool immediate = false);

    private:
        /// Stores the DirectX11 bootstrap used for rendering and presentation.
        DirectX11Bootstrap& Bootstrap;
        /// Selects vertical synchronization once; benchmark override leaves normal launches unchanged.
        UINT SyncInterval = 1;
    };
}
