#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>
#include "platform/windows/directx11/directx11_composed_frame_cache.hpp"

namespace helengine::windows {
    /// Exercises exact GPU frame reuse with synthetic pixels; never opens or captures a desktop window.
    class ComposedFrameCacheTests {
        /// Owns the hardware device used for actual copy/readback validation.
        Microsoft::WRL::ComPtr<ID3D11Device> Device;
        /// Owns the immediate context used only by these synthetic resources.
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> Context;
        /// Fails a test with the exact invariant that was violated.
        static void Require(bool condition, const char* message) {
            if (!condition) throw std::runtime_error(message);
        }
        /// Creates an unshared synthetic target with explicit dimensions and format.
        Microsoft::WRL::ComPtr<ID3D11Texture2D> Target(UINT width, UINT height, DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM, UINT samples = 1) {
            D3D11_TEXTURE2D_DESC description{};
            description.Width = width; description.Height = height;
            description.MipLevels = description.ArraySize = 1;
            description.Format = format; description.SampleDesc.Count = samples;
            description.BindFlags = D3D11_BIND_RENDER_TARGET;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
            Require(SUCCEEDED(Device->CreateTexture2D(&description, nullptr, &texture)), "Create synthetic output failed.");
            return texture;
        }
        /// Reads tightly packed bytes to verify every pixel, including alpha and edge pixels.
        std::vector<uint8_t> Read(ID3D11Texture2D* texture) {
            D3D11_TEXTURE2D_DESC description{}; texture->GetDesc(&description);
            description.BindFlags = 0; description.Usage = D3D11_USAGE_STAGING;
            description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
            Require(SUCCEEDED(Device->CreateTexture2D(&description, nullptr, &staging)), "Create staging failed.");
            Context->CopyResource(staging.Get(), texture);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            Require(SUCCEEDED(Context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "Readback failed.");
            const UINT stride=description.Width*(description.Format==DXGI_FORMAT_R16G16B16A16_FLOAT?8:4);
            std::vector<uint8_t> pixels(stride * description.Height);
            for (UINT row = 0; row < description.Height; ++row)
                std::memcpy(pixels.data() + row * stride, static_cast<uint8_t*>(mapped.pData) + row * mapped.RowPitch, stride);
            Context->Unmap(staging.Get(), 0);
            return pixels;
        }
    public:
        /// Creates a real hardware device; a missing device fails rather than replacing the test with a mock.
        ComposedFrameCacheTests() {
            Require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                D3D11_SDK_VERSION, &Device, nullptr, &Context)), "Create hardware device failed.");
        }
        /// Checks reuse, invalidation, ordered identities, exact color bytes, resource replacement and conservative fallback.
        void Run() {
            DirectX11ComposedFrameCache cache;
            auto texture = Target(19, 13);
            std::vector<uint8_t> original(19 * 13 * 4), blank(original.size(), 0);
            for (size_t i = 0; i < original.size(); ++i) original[i] = static_cast<uint8_t>((i * 37 + i / 4) % 256);
            Context->UpdateSubresource(texture.Get(), 0, nullptr, original.data(), 19 * 4, 0);
            std::vector<uint64_t> key{1, 2, 3, 4, 5, 6};
            Require(!cache.Restore(Context.Get(), texture.Get(), key), "Uninitialized cache reused a frame.");
            Require(cache.Capture(Device.Get(), Context.Get(), texture.Get(), key, 16 * 1024 * 1024), "Capture failed.");
            Context->UpdateSubresource(texture.Get(), 0, nullptr, blank.data(), 19 * 4, 0);
            Require(cache.Restore(Context.Get(), texture.Get(), key), "Stable complete frame missed cache.");
            Require(Read(texture.Get()) == original, "Color, alpha or edge bytes changed during reuse.");
            for (size_t i = 0; i < key.size(); ++i) {
                auto changed = key; ++changed[i];
                Require(!cache.Restore(Context.Get(), texture.Get(), changed), "Changed key component reused stale content.");
            }
            auto reordered = key; std::swap(reordered[0], reordered[1]);
            Require(!cache.Restore(Context.Get(), texture.Get(), reordered), "Reordered camera identity reused old composition.");
            auto extra = key; extra.push_back(0);
            Require(!cache.Restore(Context.Get(), texture.Get(), extra), "Changed membership reused old composition.");
            Require(cache.GetAllocatedBytes() == 19 * 13 * 4, "Incorrect cache byte accounting.");
            cache.Invalidate();
            Require(cache.GetAllocatedBytes() == 19 * 13 * 4, "Ordinary revision change discarded reusable storage.");
            Require(!cache.Restore(Context.Get(), texture.Get(), key), "Invalidated frame remained reusable.");
            Require(cache.Capture(Device.Get(), Context.Get(), texture.Get(), key, 16 * 1024 * 1024), "Recapture failed.");
            auto resized = Target(23, 11);
            Require(!cache.Restore(Context.Get(), resized.Get(), key), "Resized output reused old extent.");
            std::vector<uint8_t> resizedPixels(23 * 11 * 4, 79);
            Context->UpdateSubresource(resized.Get(), 0, nullptr, resizedPixels.data(), 23 * 4, 0);
            Require(cache.Capture(Device.Get(), Context.Get(), resized.Get(), key, 16 * 1024 * 1024), "Resize recapture failed.");
            Require(cache.Restore(Context.Get(), resized.Get(), key) && Read(resized.Get()) == resizedPixels, "Resized frame contents wrong.");
            Require(!cache.Capture(Device.Get(), Context.Get(), resized.Get(), key, 1), "Budget was ignored.");
            Require(!cache.Restore(Context.Get(), resized.Get(), key), "Rejected capture left a stale valid image.");
            Require(cache.GetAllocatedBytes() == 0, "Rejected budget retained color storage.");
            auto hdr = Target(23, 11, DXGI_FORMAT_R16G16B16A16_FLOAT);
            // Half-float bits include HDR headroom, a negative scRGB channel and fractional alpha.
            std::vector<uint16_t> hdrWords(23*11*4);
            const uint16_t pattern[4]={0x4400,0xb400,0x3800,0x3600};
            for(size_t i=0;i<hdrWords.size();++i)hdrWords[i]=pattern[i%4];
            Context->UpdateSubresource(hdr.Get(),0,nullptr,hdrWords.data(),23*8,0);
            const auto hdrPixels=Read(hdr.Get());
            Require(cache.Capture(Device.Get(),Context.Get(),hdr.Get(),key,32*1024*1024),"HDR capture failed.");
            Require(cache.GetAllocatedBytes()==23*11*8,"HDR byte accounting must use FP16 RGBA.");
            Require(!cache.Restore(Context.Get(),resized.Get(),key),"HDR image restored into SDR output.");
            std::fill(hdrWords.begin(),hdrWords.end(),0);
            Context->UpdateSubresource(hdr.Get(),0,nullptr,hdrWords.data(),23*8,0);
            Require(cache.Restore(Context.Get(),hdr.Get(),key)&&Read(hdr.Get())==hdrPixels,"HDR cache changed headroom, negative RGB, alpha or bits.");
            Require(!cache.Capture(Device.Get(),Context.Get(),hdr.Get(),key,23*11*8-1),"HDR cache exceeded its byte budget.");
            Require(cache.Capture(Device.Get(),Context.Get(),resized.Get(),key,16*1024*1024),"HDR-to-SDR replacement failed.");
            Require(!cache.Restore(Context.Get(),hdr.Get(),key),"SDR image restored into HDR output.");
            auto multisampled = Target(23, 11, DXGI_FORMAT_B8G8R8A8_UNORM, 4);
            Require(!cache.Capture(Device.Get(), Context.Get(), multisampled.Get(), key, 16 * 1024 * 1024), "MSAA cache should be bypassed.");
            cache.Release();
            Require(cache.GetAllocatedBytes() == 0 && !cache.Restore(Context.Get(), texture.Get(), key), "Release retained a usable frame.");
            std::cout << "PASS composed-frame cache: exact GPU pixels/alpha, key changes, order/membership, invalidation, resize, budget, HDR and MSAA\n";
        }
    };
}
/// Reports a synthetic cache regression without suppressing the failing invariant.
int main() {
    try { helengine::windows::ComposedFrameCacheTests tests; tests.Run(); return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
