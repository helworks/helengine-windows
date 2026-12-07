#include "platform/windows/directx11/directx11_temporal_render_state.hpp"
#include "platform/windows/directx11/directx11_dlss.hpp"
#include "platform/windows/win32/win32_camera_temporal_pass.hpp"

#include <DirectXMath.h>
#include <DirectXPackedVector.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <chrono>

namespace {
    /// Distinguishes unsupported GPU/driver/OS from packaging, signature and invalid-integration failures.
    bool IsUnsupportedCapability(const std::string& reason) {
        return reason.find("not packaged") != std::string::npos ||
            reason.find("eErrorNoSupportedAdapterFound") != std::string::npos ||
            reason.find("eErrorAdapterNotSupported") != std::string::npos ||
            reason.find("eErrorFeatureNotSupported") != std::string::npos ||
            reason.find("eErrorDriverOutOfDate") != std::string::npos ||
            reason.find("eErrorOSOutOfDate") != std::string::npos;
    }

    /// Rejects failed native resource creation with its real HRESULT rather than skipping the GPU test.
    void Require(HRESULT result, const char* operation) {
        if (FAILED(result)) {
            throw std::runtime_error(std::string(operation) + " failed (HRESULT " + std::to_string(result) + ").");
        }
    }

    /// Creates a persistent single-sample texture usable for offscreen input, clears and DLSS output.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> CreateTexture(ID3D11Device* device, uint32_t width, uint32_t height, DXGI_FORMAT format) {
        D3D11_TEXTURE2D_DESC description{};
        description.Width = width;
        description.Height = height;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = format;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Require(device->CreateTexture2D(&description, nullptr, texture.GetAddressOf()), "CreateTexture2D");
        return texture;
    }

    /// Initializes all pixels without capturing or reading any window or desktop surface.
    void ClearTexture(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture, const std::array<float, 4>& color) {
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
        Require(device->CreateRenderTargetView(texture, nullptr, view.GetAddressOf()), "CreateRenderTargetView");
        context->ClearRenderTargetView(view.Get(), color.data());
    }

    /// Converts half-float readback to float while preserving infinity/NaN for the finiteness assertions.
    float DecodeHalf(uint16_t value) {
        return DirectX::PackedVector::XMConvertHalfToFloat(value);
    }

    /// Reads only a generated offscreen output's center pixel and synchronizes preceding GPU evaluation.
    std::array<float, 4> ReadCenter(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture) {
        D3D11_TEXTURE2D_DESC description{};
        texture->GetDesc(&description);
        description.Usage = D3D11_USAGE_STAGING;
        description.BindFlags = 0;
        description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
        Require(device->CreateTexture2D(&description, nullptr, staging.GetAddressOf()), "Create staging texture");
        context->CopyResource(staging.Get(), texture);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        Require(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Read offscreen DLSS output");
        std::array<uint16_t, 4> packed{};
        const auto* pixel = static_cast<const uint8_t*>(mapped.pData) + (description.Height / 2) * mapped.RowPitch +
            (description.Width / 2) * sizeof(packed);
        std::memcpy(packed.data(), pixel, sizeof(packed));
        context->Unmap(staging.Get(), 0);
        return {DecodeHalf(packed[0]), DecodeHalf(packed[1]), DecodeHalf(packed[2]), DecodeHalf(packed[3])};
    }

    /// Copies a DirectX row-major matrix into the exact SDK float layout at the API boundary.
    sl::float4x4 ToStreamlineMatrix(DirectX::FXMMATRIX matrix) {
        DirectX::XMFLOAT4X4 stored{};
        DirectX::XMStoreFloat4x4(&stored, matrix);
        sl::float4x4 output{};
        for (uint32_t row = 0; row < 4; ++row) {
            output[row] = {stored.m[row][0], stored.m[row][1], stored.m[row][2], stored.m[row][3]};
        }
        return output;
    }

    /// Supplies complete, unjittered camera matrices and zero static-scene motion with explicit reset.
    sl::Constants CreateConstants(uint32_t width, uint32_t height, uint32_t frame, bool reset) {
        constexpr float nearPlane = 0.1f;
        constexpr float farPlane = 100.0f;
        constexpr float fieldOfView = 0.8f;
        const float aspect = static_cast<float>(static_cast<double>(width) / height);
        const auto projection = DirectX::XMMatrixPerspectiveFovLH(fieldOfView, aspect, nearPlane, farPlane);
        const auto identity = ToStreamlineMatrix(DirectX::XMMatrixIdentity());
        sl::Constants constants{};
        constants.cameraViewToClip = ToStreamlineMatrix(projection);
        constants.clipToCameraView = ToStreamlineMatrix(DirectX::XMMatrixInverse(nullptr, projection));
        constants.clipToPrevClip = identity;
        constants.prevClipToClip = identity;
        constants.clipToLensClip = identity;
        constants.jitterOffset = {(frame & 1) == 0 ? -0.25f : 0.25f, (frame & 2) == 0 ? -0.25f : 0.25f};
        constants.mvecScale = {1.0f, 1.0f};
        constants.cameraPinholeOffset = {0.0f, 0.0f};
        constants.cameraPos = {0.0f, 0.0f, 0.0f};
        constants.cameraUp = {0.0f, 1.0f, 0.0f};
        constants.cameraRight = {1.0f, 0.0f, 0.0f};
        constants.cameraFwd = {0.0f, 0.0f, 1.0f};
        constants.cameraNear = nearPlane;
        constants.cameraFar = farPlane;
        constants.cameraFOV = fieldOfView;
        constants.cameraAspectRatio = aspect;
        constants.depthInverted = sl::Boolean::eFalse;
        constants.cameraMotionIncluded = sl::Boolean::eTrue;
        constants.motionVectors3D = sl::Boolean::eFalse;
        constants.reset = reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
        return constants;
    }

    /// Executes actual production DLSS on two independent histories, including dynamic extent and resize.
    void EvaluateViewports(helengine::windows::DirectX11Dlss& dlss, ID3D11Device* device, ID3D11DeviceContext* context,
        uint32_t outputWidth, uint32_t outputHeight, uint32_t firstFrame) {
        sl::DLSSOptimalSettings settings{};
        if (!dlss.QuerySettings(sl::DLSSMode::eMaxQuality, outputWidth, outputHeight, settings)) {
            throw std::runtime_error(dlss.GetUnavailableReason());
        }
        auto color = CreateTexture(device, settings.renderWidthMax, settings.renderHeightMax, DXGI_FORMAT_R16G16B16A16_FLOAT);
        auto depth = CreateTexture(device, settings.renderWidthMax, settings.renderHeightMax, DXGI_FORMAT_R32_FLOAT);
        auto motion = CreateTexture(device, settings.renderWidthMax, settings.renderHeightMax, DXGI_FORMAT_R16G16_FLOAT);
        auto output = CreateTexture(device, outputWidth, outputHeight, DXGI_FORMAT_R16G16B16A16_FLOAT);
        ClearTexture(device, context, depth.Get(), {0.5f, 0.0f, 0.0f, 0.0f});
        ClearTexture(device, context, motion.Get(), {0.0f, 0.0f, 0.0f, 0.0f});
        sl::DLSSOptions options{};
        options.mode = sl::DLSSMode::eMaxQuality;
        options.outputWidth = outputWidth;
        options.outputHeight = outputHeight;
        options.colorBuffersHDR = sl::Boolean::eTrue;
        options.useAutoExposure = sl::Boolean::eTrue;
        options.alphaUpscalingEnabled = sl::Boolean::eTrue;
        for (uint32_t frame = 0; frame < 4; ++frame) {
            const uint32_t renderWidth = frame == 2 ? settings.renderWidthMin : settings.optimalRenderWidth;
            const uint32_t renderHeight = frame == 2 ? settings.renderHeightMin : settings.optimalRenderHeight;
            if (!dlss.BeginFrame(firstFrame + frame)) {
                throw std::runtime_error(dlss.GetUnavailableReason());
            }
            auto constants = CreateConstants(outputWidth, outputHeight, frame, frame == 0);
            for (const uint32_t viewport : {11u, 22u}) {
                const float alpha = viewport == 11 ? 0.25f : 0.75f;
                ClearTexture(device, context, color.Get(), {0.125f, 0.125f, 0.125f, alpha});
                ClearTexture(device, context, output.Get(), {-16.0f, -16.0f, -16.0f, -16.0f});
                if (!dlss.Evaluate(viewport, context, options, constants, color.Get(), output.Get(), depth.Get(), motion.Get(), renderWidth, renderHeight)) {
                    throw std::runtime_error(dlss.GetUnavailableReason());
                }
                const auto pixel = ReadCenter(device, context, output.Get());
                for (const float channel : pixel) {
                    if (!std::isfinite(channel)) {
                        throw std::runtime_error("DLSS returned non-finite offscreen output.");
                    }
                }
                if (pixel[0] < 0.02f || pixel[0] > 0.25f || std::abs(static_cast<double>(pixel[3]) - alpha) > 0.15) {
                    throw std::runtime_error("DLSS did not reconstruct the known HDR color and independent viewport alpha: " +
                        std::to_string(pixel[0]) + ", alpha=" + std::to_string(pixel[3]) + ".");
                }
                std::cout << "EVALUATED viewport=" << viewport << " frame=" << firstFrame + frame << " input=" << renderWidth << 'x'
                    << renderHeight << " output=" << outputWidth << 'x' << outputHeight << " alpha=" << pixel[3] << std::endl;
                context->ClearState();
            }
        }
        dlss.ReleaseViewport(11);
        dlss.ReleaseViewport(22);
    }

    /// Creates an offscreen composition swap chain through the official manual factory and swap-chain hooks.
    Microsoft::WRL::ComPtr<IDXGISwapChain1> CreateCompositionProxy(helengine::windows::DirectX11Dlss& dlss, ID3D11Device* device) {
        Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
        Require(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())), "CreateDXGIFactory1");
        if (!dlss.UpgradeFactory(factory.GetAddressOf())) {
            throw std::runtime_error(dlss.GetUnavailableReason());
        }
        DXGI_SWAP_CHAIN_DESC1 description{};
        description.Width = 64;
        description.Height = 64;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        description.BufferCount = 2;
        description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        description.Scaling = DXGI_SCALING_STRETCH;
        description.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain;
        Require(factory->CreateSwapChainForComposition(device, &description, nullptr, swapChain.GetAddressOf()), "CreateSwapChainForComposition");
        if (!dlss.UpgradeSwapChain(swapChain.GetAddressOf())) {
            throw std::runtime_error(dlss.GetUnavailableReason());
        }
        return swapChain;
    }

    /// Covers the HWND factory path, which already returns a Streamline proxy unlike composition creation.
    Microsoft::WRL::ComPtr<IDXGISwapChain1> CreateWindowProxy(helengine::windows::DirectX11Dlss& dlss, ID3D11Device* device, HWND window) {
        Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
        Require(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())), "Create HWND factory");
        if (!dlss.UpgradeFactory(factory.GetAddressOf())) throw std::runtime_error(dlss.GetUnavailableReason());
        DXGI_SWAP_CHAIN_DESC1 description{};
        description.Width=64; description.Height=64; description.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        description.SampleDesc.Count=1; description.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        description.BufferCount=2; description.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        description.Scaling=DXGI_SCALING_STRETCH; description.AlphaMode=DXGI_ALPHA_MODE_IGNORE;
        Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain;
        Require(factory->CreateSwapChainForHwnd(device,window,&description,nullptr,nullptr,swapChain.GetAddressOf()), "Create HWND swap chain");
        if (!dlss.UpgradeSwapChain(swapChain.GetAddressOf())) throw std::runtime_error(dlss.GetUnavailableReason());
        if (!dlss.IsAvailable()) throw std::runtime_error("HWND creation disabled DLSS.");
        return swapChain;
    }
    /// Exercises the renderer's actual asynchronous camera helper through native-alpha offscreen composition.
    void EvaluateCameraHelper(helengine::windows::DirectX11Dlss& dlss, ID3D11Device* device, ID3D11DeviceContext* context, IDXGISwapChain* presentation) {
        helengine::windows::Win32CameraTemporalPass camera(device);
        constexpr uint32_t width = 3840, height = 2160, viewportId = 33;
        const auto timeout = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!camera.Prepare(dlss, 1, width, height, 2.0 / 3.0)) {
            if (!dlss.IsAvailable()) {
                throw std::runtime_error(dlss.GetUnavailableReason());
            }
            if (std::chrono::steady_clock::now() >= timeout) {
                throw std::runtime_error("Temporal helper shader preparation exceeded ten seconds.");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        auto target = CreateTexture(device, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT);
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> targetView;
        Require(device->CreateRenderTargetView(target.Get(), nullptr, targetView.GetAddressOf()), "Create camera helper output target");
        for (uint32_t frame = 0; frame < 3; ++frame) {
            if (!camera.Prepare(dlss, frame == 1 ? 4 : 1, width, height, 0.5) || !dlss.BeginFrame(9 + frame)) {
                throw std::runtime_error("Prepared camera helper failed while changing the logical render extent.");
            }
            const auto internal=camera.Viewport();
            if (static_cast<uint32_t>(internal.Height)!=(frame==1 ? 720u : 1080u)) throw std::runtime_error("Real 4K SDK tier transition used the wrong input resolution.");
            std::cout << "TIER_EVALUATION input=" << internal.Width << "x" << internal.Height << " output=" << width << "x" << height << std::endl;
            camera.BeginColor(context);
            const float color[] = {0.125f, 0.125f, 0.125f, 0.5f};
            context->ClearRenderTargetView(camera.GetColorTarget(), color);
            auto constants = CreateConstants(width, height, frame, frame == 0);
            DirectX::XMFLOAT4X4 cameraMatrix{};
            std::memcpy(&cameraMatrix, &constants.cameraViewToClip, sizeof(cameraMatrix));
            camera.BeginMotion(context, cameraMatrix);
            if (!camera.Evaluate(dlss, viewportId, context, constants)) {
                throw std::runtime_error(dlss.GetUnavailableReason());
            }
            ClearTexture(device, context, target.Get(), {0.0f, 0.0f, 0.0f, 0.0f});
            const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
            camera.Present(context, targetView.Get(), viewport, true, 1.0f, false, nullptr);
            const auto pixel = ReadCenter(device, context, target.Get());
            if (!std::isfinite(pixel[0]) || !std::isfinite(pixel[3]) || std::abs(static_cast<double>(pixel[3]) - (camera.IsMotionDebugEnabled() ? 1.0 : 0.5)) > 0.15) {
                throw std::runtime_error("The real camera helper did not preserve finite native output and reconstructed alpha.");
            }
            if(camera.IsMotionDebugEnabled() && (std::abs(pixel[0])>0.001f || std::abs(pixel[1])>0.001f || std::abs(pixel[2])>0.001f)) throw std::runtime_error("Zero motion did not visualize as black.");
            Require(presentation->Present(0,0), "Present synthetic DLSS frame" );
            std::cout << "CAMERA_HELPER_EVALUATED frame=" << 9 + frame << " alpha=" << pixel[3] << std::endl;
            context->ClearState();
        }
        dlss.ReleaseViewport(viewportId);
    }
}

/// Runs one isolated SDK process; unavailable RTX is a distinct skip, while WARP/missing-runtime modes assert fallback.
int main(int argc, char** argv) {
    try {
        const bool warp = argc > 1 && std::string(argv[1]) == "--warp";
        const bool missing = argc > 1 && std::string(argv[1]) == "--expect-missing-runtime";
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        if (argc>1 && std::string(argv[1])=="--native-timing") {
            D3D_FEATURE_LEVEL level{};
            Require(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,device.GetAddressOf(),&level,context.GetAddressOf()),"Create native timing WARP device");
            helengine::windows::DirectX11TemporalRenderState state;
            state.AttachDevice(device.Get(),context.Get());
            state.Configure(0,false,2.0);
            auto target=CreateTexture(device.Get(),64,64,DXGI_FORMAT_R16G16B16A16_FLOAT);
            for(int frame=0;frame<5;++frame) {
                state.BeginFrame();state.BeginSegment();
                ClearTexture(device.Get(),context.Get(),target.Get(),{0.1f,0.1f,0.1f,1.0f});
                state.EndSegment();state.EndFrame();
                ReadCenter(device.Get(),context.Get(),target.Get());
            }
            if (!(state.GetGpuMilliseconds()>0) || !std::isfinite(state.GetGpuMilliseconds())) throw std::runtime_error("Native rendering did not expose measured GPU milliseconds.");
            std::cout << "PASS native GPU telemetry without DLSS: " << state.GetGpuMilliseconds() << " ms" << std::endl;
            return 0;
        }
        helengine::windows::DirectX11Dlss dlss;
        if (!dlss.InitializeBeforeDevice()) {
            std::cout << "UNAVAILABLE: " << dlss.GetUnavailableReason() << std::endl;
            if (missing) {
                const std::string reason = dlss.GetUnavailableReason();
                if (reason.find("not packaged") == std::string::npos || dlss.AttachDevice(nullptr) || reason != dlss.GetUnavailableReason()) {
                    throw std::runtime_error("Missing runtime did not retain its precise initialization failure reason.");
                }
                return 0;
            }
            return IsUnsupportedCapability(dlss.GetUnavailableReason()) ? 77 : 1;
        }
        if (missing) {
            throw std::runtime_error("Missing-runtime assertion was run with the runtime packaged.");
        }
        D3D_FEATURE_LEVEL level{};
        Require(D3D11CreateDevice(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
            nullptr, 0, D3D11_SDK_VERSION, device.GetAddressOf(), &level, context.GetAddressOf()), "D3D11CreateDevice");
        if (!dlss.AttachDevice(device.Get())) {
            std::cout << "UNAVAILABLE: " << dlss.GetUnavailableReason() << std::endl;
            const bool validWarpFallback = warp && dlss.GetUnavailableReason().find("eErrorAdapterNotSupported") != std::string::npos;
            const bool unsupported = IsUnsupportedCapability(dlss.GetUnavailableReason());
            dlss.Shutdown();
            return validWarpFallback ? 0 : unsupported && !warp ? 77 : 1;
        }
        if (warp) {
            throw std::runtime_error("WARP was incorrectly reported as DLSS-capable.");
        }
        for (int mode=1;mode<=5;++mode) {
            sl::DLSSOptimalSettings bounds{};
            if (!dlss.QuerySettings(helengine::windows::Win32CameraTemporalPass::SdkMode(mode),3840,2160,bounds)) throw std::runtime_error(dlss.GetUnavailableReason());
            std::cout << "SDK_BOUNDS mode=" << mode << " min=" << bounds.renderWidthMin << "x" << bounds.renderHeightMin
                << " optimal=" << bounds.optimalRenderWidth << "x" << bounds.optimalRenderHeight << " max=" << bounds.renderWidthMax << "x" << bounds.renderHeightMax << std::endl;
        }
        const HWND window=CreateWindowExW(0,L"STATIC",L"DLSS hidden regression",WS_POPUP,0,0,64,64,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if (!window) throw std::runtime_error("Cannot create hidden test HWND.");
        std::unique_ptr<std::remove_pointer_t<HWND>,decltype(&DestroyWindow)> windowOwner(window,&DestroyWindow);
        auto windowSwapChain=CreateWindowProxy(dlss,device.Get(),window);
        auto swapChain = CreateCompositionProxy(dlss, device.Get());
        EvaluateViewports(dlss, device.Get(), context.Get(), 1280, 720, 1);
        EvaluateViewports(dlss, device.Get(), context.Get(), 960, 540, 5);
        EvaluateCameraHelper(dlss, device.Get(), context.Get(),swapChain.Get());
        dlss.Shutdown();
        if (!dlss.GetUnavailableReason().empty()) throw std::runtime_error(dlss.GetUnavailableReason());
        swapChain.Reset();
        windowSwapChain.Reset();
        std::cout << "PASS: actual DLSS execution, independent alpha histories, dynamic input extent, resize/reset and safe proxy release after shutdown." << std::endl;
        return 0;
    }
    catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << std::endl;
        return 1;
    }
}
