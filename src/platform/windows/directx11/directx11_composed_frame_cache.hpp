#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace helengine::windows {
    /// Retains an exact, complete SDR or linear HDR composition without holding swapchain resources or changing alpha/color interpretation.
    class DirectX11ComposedFrameCache {
        /// Owns only private single-sample color storage; never a reference to a presentation buffer.
        Microsoft::WRL::ComPtr<ID3D11Texture2D> Color;
        /// Stores the exact ordered camera/generation identity, avoiding probabilistic hash collisions.
        std::vector<uint64_t> Key;
        /// Stores allocation dimensions for matching the current output before any GPU copy.
        UINT Width = 0, Height = 0;
        /// Requires exact format compatibility for copies and byte accounting.
        DXGI_FORMAT Format = DXGI_FORMAT_UNKNOWN;
        /// Allows reuse only after a complete capture, never after allocation or rejected work.
        bool Valid = false;
        /// Checks copy compatibility without altering the current output's format or sample quality.
        static bool Supported(const D3D11_TEXTURE2D_DESC& description) {
            return description.Width > 0 && description.Height > 0
                && (description.Format == DXGI_FORMAT_B8G8R8A8_UNORM || description.Format == DXGI_FORMAT_R16G16B16A16_FLOAT)
                && description.SampleDesc.Count == 1 && description.SampleDesc.Quality == 0
                && description.ArraySize == 1 && description.MipLevels == 1;
        }
    public:
        /// Reports private color storage so the owner can enforce the shared retention budget before new layer allocations.
        uint64_t GetAllocatedBytes() const { return Color ? uint64_t(Width) * Height * (Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4) : 0; }
        /// Prevents reuse across camera lifetime changes, interrupted rendering or unsupported content.
        void Invalidate() { Valid = false; }
        /// Releases bounded storage before direct rendering can allocate additional retained layers.
        void Release() { Invalidate(); Color.Reset(); Width = Height = 0; Format = DXGI_FORMAT_UNKNOWN; Key.clear(); }
        /// Restores every output pixel using one ordered GPU copy; does not flush, wait, map or suppress presentation.
        bool Restore(ID3D11DeviceContext* context, ID3D11Texture2D* destination, const std::vector<uint64_t>& key) {
            if (!Valid || !Color || Key != key || !destination) return false;
            D3D11_TEXTURE2D_DESC description{}; destination->GetDesc(&description);
            if (!Supported(description) || description.Width != Width || description.Height != Height || description.Format != Format) return false;
            context->OMSetRenderTargets(0, nullptr, nullptr);
            context->CopyResource(destination, Color.Get());
            return true;
        }
        /// Publishes a complete frame into bounded color storage; unsupported outputs release the private allocation and render normally.
        bool Capture(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* source,
            const std::vector<uint64_t>& key, uint64_t availableBytes) {
            Invalidate();
            D3D11_TEXTURE2D_DESC description{};
            if (source) source->GetDesc(&description);
            const uint64_t pixelBytes=description.Format==DXGI_FORMAT_R16G16B16A16_FLOAT?8:4;
            const uint64_t bytes = uint64_t(description.Width) * description.Height * pixelBytes;
            if (!Supported(description) || bytes > std::min<uint64_t>(availableBytes, 4ull * 1024 * 1024 * pixelBytes)) {
                Color.Reset(); Width = Height = 0; Format = DXGI_FORMAT_UNKNOWN; return false;
            }
            if (!Color || Width != description.Width || Height != description.Height) {
                Color.Reset();
                description.Usage = D3D11_USAGE_DEFAULT;
                description.BindFlags = description.CPUAccessFlags = description.MiscFlags = 0;
                const HRESULT result = device->CreateTexture2D(&description, nullptr, &Color);
                if (FAILED(result)) throw std::runtime_error("Create final composition texture failed, HRESULT=" + std::to_string(result));
                Width = description.Width; Height = description.Height; Format = description.Format;
            }
            context->OMSetRenderTargets(0, nullptr, nullptr);
            context->CopyResource(Color.Get(), source);
            Key = key; Valid = true;
            return true;
        }
    };
}
