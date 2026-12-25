#pragma once
#include "directx9_bootstrap.hpp"
#include "RuntimeTexture.hpp"

namespace helengine::windows {
    /// Owns one unmodified RGBA8 asset uploaded as a native D3D9 ARGB texture.
    class DirectX9RuntimeTexture : public RuntimeTexture {
    public:
        /// GPU texture kept in the managed pool across resets.
        Microsoft::WRL::ComPtr<IDirect3DTexture9> Resource;
        /// Releases native ownership and inherited runtime metadata.
        void Dispose() override { Resource.Reset(); RuntimeTexture::Dispose(); }
    };
}
