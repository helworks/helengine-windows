#pragma once
#include "platform/windows/directx11/directx11_dlss.hpp"
#include "platform/windows/directx11/directx11_shader_compilation.hpp"
#include "platform/windows/win32/win32_camera_temporal_shader.hpp"
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
namespace helengine::windows {
    /// <summary>Owns one camera's independent DLSS history, exact deformed vertices, motion/depth and fixed-size
    /// output.</summary>
    class Win32CameraTemporalPass {
        /// <summary>Preserves the prior submitted object transform and actual GPU vertices, including compute
        /// skinning.</summary>
        struct ObjectHistory {
            /// <summary>Stores previous deformed vertices with the original renderer's complete 32-byte
            /// stride.</summary>
            Microsoft::WRL::ComPtr<ID3D11Buffer> Vertices;
            /// <summary>Stores the last unjittered world-to-clip transform for this camera and object.</summary>
            DirectX::XMFLOAT4X4 Clip{};
            /// <summary>Records the last submitted camera frame so reappearing objects cannot use stale
            /// velocities.</summary>
            uint64_t Frame = 0;
        };
        /// <summary>Matches the explicitly IEEE32 HLSL constant-buffer ABI.</summary>
        struct Parameters {
            /// <summary>Transforms current local geometry without jitter.</summary>
            DirectX::XMFLOAT4X4 Current{};
            /// <summary>Transforms previous deformed local geometry without jitter.</summary>
            DirectX::XMFLOAT4X4 Previous{};
            /// <summary>Stores source width/height and jitter in source pixels.</summary>
            DirectX::XMFLOAT4 RenderSize{};
            /// <summary>Stores pass-specific output dimensions or output encoding and viewport origin.</summary>
            DirectX::XMFLOAT4 Presentation{};
        };
        /// <summary>Retains the device that owns every camera-local resource.</summary>
        Microsoft::WRL::ComPtr<ID3D11Device> Device;
        /// <summary>Compiles temporal entries without blocking the render thread.</summary>
        std::unique_ptr<DirectX11ShaderCompilation> Compilation;
        /// <summary>Stores exact vertex history per drawable identity, never per shared runtime mesh.</summary>
        std::unordered_map<const void *, ObjectHistory> Objects;
        /// <summary>Allocates source color once at SDK maximum size; tagged logical extents change without
        /// reallocating.</summary>
        Microsoft::WRL::ComPtr<ID3D11Texture2D> Color;
        /// <summary>Owns native output independent of dynamic input size.</summary>
        Microsoft::WRL::ComPtr<ID3D11Texture2D> Output;
        /// <summary>Stores normalized previous-minus-current screen motion.</summary>
        Microsoft::WRL::ComPtr<ID3D11Texture2D> Motion;
        /// <summary>Owns standard nonreversed camera depth for DLSS and native occlusion.</summary>
        Microsoft::WRL::ComPtr<ID3D11Texture2D> Depth;
        /// <summary>Receives scene-linear color including existing toon/effect composition.</summary>
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> ColorTarget;
        /// <summary>Receives separately rasterized motion within the eight-MRT limit.</summary>
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> MotionTarget;
        /// <summary>Tests motion against nearest visible geometry.</summary>
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> DepthTarget;
        /// <summary>Samples native DLSS output during display encoding.</summary>
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> OutputView;
        /// <summary>Samples the actual motion buffer for diagnostic display.</summary>
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> MotionView;
        /// <summary>Enables motion visualization only for an explicitly requested diagnostic launch.</summary>
        bool DebugMotion = false;
        /// <summary>Samples input depth while preparing the native geometry pass.</summary>
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> DepthView;
        /// <summary>Rasterizes current and previous deformation streams together.</summary>
        Microsoft::WRL::ComPtr<ID3D11VertexShader> MotionVertex;
        /// <summary>Writes visible previous-to-current motion with diffuse alpha rejection.</summary>
        Microsoft::WRL::ComPtr<ID3D11PixelShader> MotionPixel;
        /// <summary>Generates an allocation-free fullscreen triangle.</summary>
        Microsoft::WRL::ComPtr<ID3D11VertexShader> FullscreenVertex;
        /// <summary>Encodes reconstructed radiance for the existing SDR/HDR presentation contract.</summary>
        Microsoft::WRL::ComPtr<ID3D11PixelShader> PresentPixel;
        /// <summary>Copies scene depth into the native pass without screen-space repositioning geometry.</summary>
        Microsoft::WRL::ComPtr<ID3D11PixelShader> NativeDepthPixel;
        /// <summary>Combines current and prior 32-byte geometry streams.</summary>
        Microsoft::WRL::ComPtr<ID3D11InputLayout> MotionLayout;
        /// <summary>Uploads the current object/pass data without transient allocations.</summary>
        Microsoft::WRL::ComPtr<ID3D11Buffer> Buffer;
        /// <summary>Samples reconstructed radiance with clamped linear filtering.</summary>
        Microsoft::WRL::ComPtr<ID3D11SamplerState> Sampler;
        /// <summary>Enables ordinary nearest-depth ownership for the dedicated motion pass.</summary>
        Microsoft::WRL::ComPtr<ID3D11DepthStencilState> MotionDepth;
        /// <summary>Writes native depth unconditionally during fullscreen seeding.</summary>
        Microsoft::WRL::ComPtr<ID3D11DepthStencilState> SeedDepth;
        /// <summary>Disables depth for final premultiplied radiance composition.</summary>
        Microsoft::WRL::ComPtr<ID3D11DepthStencilState> NoDepth;
        /// <summary>Uses premultiplied source-over for scene composition.</summary>
        Microsoft::WRL::ComPtr<ID3D11BlendState> CompositeBlend;
        /// <summary>Disables blending while writing motion or depth.</summary>
        Microsoft::WRL::ComPtr<ID3D11BlendState> OpaqueBlend;
        /// <summary>Disables inherited culling and scissor state during fullscreen work.</summary>
        Microsoft::WRL::ComPtr<ID3D11RasterizerState> FullscreenRasterizer;
        /// <summary>Stores the prior unjittered camera matrix for reprojection and cut detection.</summary>
        DirectX::XMFLOAT4X4 PreviousCamera{};
        /// <summary>Stores the current unjittered camera matrix until successful evaluation.</summary>
        DirectX::XMFLOAT4X4 CurrentCamera{};
        /// <summary>Stores current source dimensions without tying output dimensions to them.</summary>
        UINT Width = 0, Height = 0;
        /// <summary>Stores fixed output dimensions, whose changes invalidate history.</summary>
        UINT OutputWidth = 0, OutputHeight = 0;
        /// <summary>Advances once for each successful camera submission.</summary>
        uint64_t Frame = 0;
        /// <summary>Requests a reset after first use, cuts, mode changes or fixed-output resize.</summary>
        bool Reset = true;
        /// <summary>Retains whether all immutable resources are ready.</summary>
        bool Prepared = false;
        /// <summary>Stores the selected SDK quality mode for exact history resets.</summary>
        int Mode = 0;
        /// <summary>Retains SDK min/max extents independently for each camera.</summary>
        sl::DLSSOptimalSettings Settings{};
        /// <summary>Stores current subpixel projection offset in input pixel coordinates.</summary>
        DirectX::XMFLOAT2 Jitter{};
        /// <summary>Rejects resource and shader failures with their actual operation.</summary>
        static void Check(HRESULT result, const char *operation) {
            if (FAILED(result))
                throw std::runtime_error(std::string(operation) + ": " + std::to_string(result));
        }
        /// <summary>Computes bounded Halton samples for the temporal projection sequence.</summary>
        static double Halton(uint64_t index, uint32_t base) {
            double result = 0, fraction = 1;
            while (index) {
                fraction /= base;
                result += fraction * (index % base);
                index /= base;
            }
            return result;
        }
        /// <summary>Converts a row-major native matrix to the SDK's row-major representation.</summary>
        static sl::float4x4 SdkMatrix(const DirectX::XMFLOAT4X4 &matrix) {
            sl::float4x4 result;
            std::memcpy(&result, &matrix, sizeof(matrix));
            return result;
        }
        /// <summary>Creates a sampled texture with optional render/depth/UAV roles, failing atomically at camera
        /// preparation.</summary>
        void CreateTexture(UINT width, UINT height, DXGI_FORMAT format, UINT bind,
                           Microsoft::WRL::ComPtr<ID3D11Texture2D> &texture) {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = format;
            desc.SampleDesc.Count = 1;
            desc.BindFlags = bind;
            Check(Device->CreateTexture2D(&desc, nullptr, texture.ReleaseAndGetAddressOf()), "Create temporal texture");
        }
        /// <summary>Uploads pass-local constants and reserves only b7 for both shader stages.</summary>
        void Upload(ID3D11DeviceContext *context, const Parameters &values) {
            context->UpdateSubresource(Buffer.Get(), 0, nullptr, &values, 0, 0);
            auto *buffer = Buffer.Get();
            context->VSSetConstantBuffers(7, 1, &buffer);
            context->PSSetConstantBuffers(7, 1, &buffer);
        }
        /// <summary>Binds immutable fullscreen state without retaining scene material state.</summary>
        void Fullscreen(ID3D11DeviceContext *context, ID3D11PixelShader *pixel) {
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(FullscreenVertex.Get(), nullptr, 0);
            context->PSSetShader(pixel, nullptr, 0);
            context->RSSetState(FullscreenRasterizer.Get());
        }

      public:
        /// <summary>Creates one explicitly identified camera's independent temporal resources.</summary>
        explicit Win32CameraTemporalPass(ID3D11Device *device) : Device(device) {
            if (!device)
                throw std::invalid_argument("Temporal camera requires a device.");
            wchar_t diagnostic[2]{};
            DebugMotion = GetEnvironmentVariableW(L"HELENGINE_DLSS_DEBUG_MOTION", diagnostic, 2) == 1 && diagnostic[0] == L'1';
            std::vector<DirectX11ShaderRequest> requests;
            for (const auto *entry : {"MotionVS", "MotionPS", "FullscreenVS", "PresentPS", "NativeDepthPS"})
                requests.push_back({CameraTemporalShader,
                                    "camera-temporal",
                                    entry,
                                    std::string(entry).find("VS") != std::string::npos ? "vs_5_0" : "ps_5_0",
                                    D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3,
                                    {}});
            Compilation = std::make_unique<DirectX11ShaderCompilation>(std::move(requests));
        }
        /// <summary>Maps the persisted backend-neutral mode to the official SDK enumeration.</summary>
        static sl::DLSSMode SdkMode(int mode) {
            switch (mode) {
            case 1:
                return sl::DLSSMode::eMaxQuality;
            case 2:
                return sl::DLSSMode::eBalanced;
            case 3:
                return sl::DLSSMode::eMaxPerformance;
            case 4:
                return sl::DLSSMode::eUltraPerformance;
            case 5:
                return sl::DLSSMode::eDLAA;
            default:
                return sl::DLSSMode::eOff;
            }
        }
        /// <summary>Prepares shaders asynchronously, refreshes SDK extents on fixed-output/mode changes and keeps
        /// history across dynamic changes.</summary>
        bool Prepare(DirectX11Dlss &dlss, int mode, UINT outputWidth, UINT outputHeight, double scale) {
            if (mode < 1 || mode > 5 || !outputWidth || !outputHeight || !std::isfinite(scale) || scale <= 0 ||
                scale > 1)
                throw std::invalid_argument(
                    "Temporal preparation requires enabled DLSS, positive output dimensions and scale within (0,1].");
            const bool settingsChanged = Mode != mode || OutputWidth != outputWidth || OutputHeight != outputHeight;
            if (!Prepared) {
                DirectX11ShaderCompilation::Bytecodes code;
                if (!Compilation->TryGetBytecodes(code))
                    return false;
                Check(Device->CreateVertexShader(code[0]->GetBufferPointer(), code[0]->GetBufferSize(), nullptr,
                                                 &MotionVertex),
                      "Create motion VS");
                Check(Device->CreatePixelShader(code[1]->GetBufferPointer(), code[1]->GetBufferSize(), nullptr,
                                                &MotionPixel),
                      "Create motion PS");
                Check(Device->CreateVertexShader(code[2]->GetBufferPointer(), code[2]->GetBufferSize(), nullptr,
                                                 &FullscreenVertex),
                      "Create temporal fullscreen VS");
                Check(Device->CreatePixelShader(code[3]->GetBufferPointer(), code[3]->GetBufferSize(), nullptr,
                                                &PresentPixel),
                      "Create temporal presentation PS");
                Check(Device->CreatePixelShader(code[4]->GetBufferPointer(), code[4]->GetBufferSize(), nullptr,
                                                &NativeDepthPixel),
                      "Create native depth PS");
                const D3D11_INPUT_ELEMENT_DESC layout[] = {
                    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                    {"PREVIOUSPOSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0}};
                Check(Device->CreateInputLayout(layout, 3, code[0]->GetBufferPointer(), code[0]->GetBufferSize(),
                                                &MotionLayout),
                      "Create temporal motion layout");
                D3D11_BUFFER_DESC buffer{};
                buffer.ByteWidth = sizeof(Parameters);
                buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                Check(Device->CreateBuffer(&buffer, nullptr, &Buffer), "Create temporal constants");
                D3D11_SAMPLER_DESC sampler{};
                sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                sampler.MaxLOD = D3D11_FLOAT32_MAX;
                Check(Device->CreateSamplerState(&sampler, &Sampler), "Create temporal sampler");
                D3D11_DEPTH_STENCIL_DESC depth{};
                depth.DepthEnable = TRUE;
                depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
                depth.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
                Check(Device->CreateDepthStencilState(&depth, &MotionDepth), "Create temporal motion depth");
                depth.DepthFunc = D3D11_COMPARISON_ALWAYS;
                Check(Device->CreateDepthStencilState(&depth, &SeedDepth), "Create native seed depth");
                depth.DepthEnable = FALSE;
                Check(Device->CreateDepthStencilState(&depth, &NoDepth), "Create temporal no-depth");
                D3D11_BLEND_DESC blend{};
                blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                Check(Device->CreateBlendState(&blend, &OpaqueBlend), "Create motion blend");
                auto &target = blend.RenderTarget[0];
                target.BlendEnable = TRUE;
                target.SrcBlend = D3D11_BLEND_ONE;
                target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
                target.BlendOp = D3D11_BLEND_OP_ADD;
                target.SrcBlendAlpha = D3D11_BLEND_ONE;
                target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
                target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
                Check(Device->CreateBlendState(&blend, &CompositeBlend), "Create temporal composition blend");
                D3D11_RASTERIZER_DESC raster{};
                raster.FillMode = D3D11_FILL_SOLID;
                raster.CullMode = D3D11_CULL_NONE;
                raster.DepthClipEnable = TRUE;
                Check(Device->CreateRasterizerState(&raster, &FullscreenRasterizer), "Create temporal rasterizer");
                Compilation.reset();
                Prepared = true;
            }
            if (settingsChanged) {
                if (!dlss.QuerySettings(SdkMode(mode), outputWidth, outputHeight, Settings))
                    return false;
                if (!Settings.renderWidthMin || !Settings.renderHeightMin ||
                    Settings.renderWidthMax < Settings.renderWidthMin ||
                    Settings.renderHeightMax < Settings.renderHeightMin)
                    throw std::runtime_error("DLSS returned invalid render extents.");
                CreateTexture(outputWidth, outputHeight, DXGI_FORMAT_R16G16B16A16_FLOAT,
                              D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, Output);
                Check(Device->CreateShaderResourceView(Output.Get(), nullptr, OutputView.ReleaseAndGetAddressOf()),
                      "Create DLSS output SRV");
                CreateTexture(Settings.renderWidthMax, Settings.renderHeightMax, DXGI_FORMAT_R16G16B16A16_FLOAT,
                              D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, Color);
                Check(Device->CreateRenderTargetView(Color.Get(), nullptr, ColorTarget.ReleaseAndGetAddressOf()),
                      "Create DLSS input RTV");
                CreateTexture(Settings.renderWidthMax, Settings.renderHeightMax, DXGI_FORMAT_R16G16_FLOAT,
                              D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, Motion);
                Check(Device->CreateRenderTargetView(Motion.Get(), nullptr, MotionTarget.ReleaseAndGetAddressOf()),
                      "Create motion RTV");
                Check(Device->CreateShaderResourceView(Motion.Get(), nullptr, MotionView.ReleaseAndGetAddressOf()), "Create motion debug SRV");
                CreateTexture(Settings.renderWidthMax, Settings.renderHeightMax, DXGI_FORMAT_R32_TYPELESS,
                              D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DEPTH_STENCIL, Depth);
                D3D11_DEPTH_STENCIL_VIEW_DESC depth{};
                depth.Format = DXGI_FORMAT_D32_FLOAT;
                depth.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
                Check(Device->CreateDepthStencilView(Depth.Get(), &depth, DepthTarget.ReleaseAndGetAddressOf()),
                      "Create temporal depth DSV");
                D3D11_SHADER_RESOURCE_VIEW_DESC view{};
                view.Format = DXGI_FORMAT_R32_FLOAT;
                view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                view.Texture2D.MipLevels = 1;
                Check(Device->CreateShaderResourceView(Depth.Get(), &view, DepthView.ReleaseAndGetAddressOf()),
                      "Create temporal depth SRV");

                Mode = mode;
                OutputWidth = outputWidth;
                OutputHeight = outputHeight;
                Reset = true;
            }
            // A newly registered quality camera starts at the SDK's real internal optimum, before shared bounds exist.
            if (settingsChanged)
                scale = std::min(scale, std::min(Settings.optimalRenderWidth / static_cast<double>(outputWidth),
                                                 Settings.optimalRenderHeight / static_cast<double>(outputHeight)));
            const UINT width = std::clamp(static_cast<UINT>(std::lround(outputWidth * scale)), Settings.renderWidthMin,
                                          Settings.renderWidthMax);
            const UINT height = std::clamp(static_cast<UINT>(std::lround(outputHeight * scale)),
                                           Settings.renderHeightMin, Settings.renderHeightMax);
            Width = width;
            Height = height;
            const uint64_t phases =
                std::max<uint64_t>(8, static_cast<uint64_t>(std::ceil(8.0 * outputWidth * outputHeight /
                                                                      (static_cast<double>(Width) * Height))));
            const auto sample = Frame % phases + 1;
            Jitter = {static_cast<float>(Halton(sample, 2) - 0.5), static_cast<float>(Halton(sample, 3) - 0.5)};
            return true;
        }
        /// <summary>Returns SDK bounds to the shared GPU-budget controller.</summary>
        const sl::DLSSOptimalSettings &GetSettings() const {
            return Settings;
        }
        /// <summary>Returns the actual input viewport, always anchored at the tagged origin.</summary>
        D3D11_VIEWPORT Viewport() const {
            return {0, 0, static_cast<float>(Width), static_cast<float>(Height), 0, 1};
        }
        /// <summary>Returns the current jitter in source pixels for both camera projection and SDK constants.</summary>
        DirectX::XMFLOAT2 GetJitter() const {
            return Jitter;
        }
        /// <summary>Exposes the scene-linear destination to the existing toon compositor.</summary>
        ID3D11RenderTargetView *GetColorTarget() const {
            return ColorTarget.Get();
        }
        /// <summary>Clears the current source without changing fixed output dimensions.</summary>
        void BeginColor(ID3D11DeviceContext *context) {
            const float zero[4]{};
            context->ClearRenderTargetView(ColorTarget.Get(), zero);
        }
        /// <summary>Starts the separate motion/depth pass, including camera reprojection for every visible
        /// vertex.</summary>
        void BeginMotion(ID3D11DeviceContext *context, const DirectX::XMFLOAT4X4 &camera) {
            CurrentCamera = camera;
            if (Frame) {
                double difference = 0;
                for (unsigned index = 0; index < 16; ++index)
                    difference = std::max(
                        difference, std::abs(static_cast<double>((&camera._11)[index]) - (&PreviousCamera._11)[index]));
                if (difference > 2)
                    Reset = true;
            }
            const float zero[4]{};
            context->ClearRenderTargetView(MotionTarget.Get(), zero);
            context->ClearDepthStencilView(DepthTarget.Get(), D3D11_CLEAR_DEPTH, 1, 0);
            auto *target = MotionTarget.Get();
            context->OMSetRenderTargets(1, &target, DepthTarget.Get());
            auto viewport = Viewport();
            context->RSSetViewports(1, &viewport);
            context->OMSetDepthStencilState(MotionDepth.Get(), 0);
            context->OMSetBlendState(OpaqueBlend.Get(), nullptr, 0xffffffff);
        }
        /// <summary>Rejects stale vertex correspondence after static batch membership or geometry changes.</summary>
        void InvalidateStaticBatch(const void* identity) { Objects.erase(identity); Reset=true; }
        /// <summary>Binds current and previous vertex streams with the explicit mesh stride.</summary>
        void BindObject(ID3D11DeviceContext *context, const void *identity, ID3D11Buffer *vertices,
                        const DirectX::XMFLOAT4X4 &clip, UINT vertexStride=32) {
            auto &history = Objects[identity];
            D3D11_BUFFER_DESC description{};
            vertices->GetDesc(&description);
            if (!history.Vertices) {
                description.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                description.MiscFlags = 0;
                description.StructureByteStride = 0;
                description.Usage = D3D11_USAGE_DEFAULT;
                description.CPUAccessFlags = 0;
                Check(Device->CreateBuffer(&description, nullptr, &history.Vertices),
                      "Create previous deformed vertices");
                context->CopyResource(history.Vertices.Get(), vertices);
                history.Clip = clip;
            }
            D3D11_BUFFER_DESC previous{};
            history.Vertices->GetDesc(&previous);
            if (previous.ByteWidth != description.ByteWidth) {
                Objects.erase(identity);
                Reset = true;
                BindObject(context, identity, vertices, clip,vertexStride);
                return;
            }
            const bool valid = !Reset && history.Frame + 1 == Frame;
            Parameters parameters{};
            DirectX::XMStoreFloat4x4(&parameters.Current, DirectX::XMMatrixTranspose(DirectX::XMLoadFloat4x4(&clip)));
            DirectX::XMStoreFloat4x4(&parameters.Previous, DirectX::XMMatrixTranspose(
                                                               DirectX::XMLoadFloat4x4(valid ? &history.Clip : &clip)));
            parameters.RenderSize = {static_cast<float>(Width), static_cast<float>(Height), Jitter.x, Jitter.y};
            Upload(context, parameters);
            ID3D11Buffer *streams[] = {vertices, valid ? history.Vertices.Get() : vertices};
            UINT strides[] = {vertexStride, vertexStride}, offsets[] = {0, 0};
            context->IASetVertexBuffers(0, 2, streams, strides, offsets);
            context->OMSetDepthStencilState(MotionDepth.Get(), 0);
            context->OMSetBlendState(OpaqueBlend.Get(), nullptr, 0xffffffff);
            context->IASetInputLayout(MotionLayout.Get());
            context->VSSetShader(MotionVertex.Get(), nullptr, 0);
            context->PSSetShader(MotionPixel.Get(), nullptr, 0);
        }
        /// <summary>Snapshots the submitted GPU deformation only after all its material slots consumed the previous
        /// frame.</summary>
        void EndObject(ID3D11DeviceContext *context, const void *identity, ID3D11Buffer *vertices,
                       const DirectX::XMFLOAT4X4 &clip) {
            auto &history = Objects.at(identity);
            context->CopyResource(history.Vertices.Get(), vertices);
            history.Clip = clip;
            history.Frame = Frame;
        }
        /// <summary>Evaluates actual DLSS using source HDR, real raster depth/motion and separate alpha
        /// history.</summary>
        bool Evaluate(DirectX11Dlss &dlss, uint32_t viewportId, ID3D11DeviceContext *context, sl::Constants constants) {
            context->OMSetRenderTargets(0, nullptr, nullptr);
            constants.jitterOffset = {Jitter.x, Jitter.y};
            constants.mvecScale = {1, 1};
            constants.cameraPinholeOffset = {0, 0};
            constants.depthInverted = sl::Boolean::eFalse;
            constants.cameraMotionIncluded = sl::Boolean::eTrue;
            constants.motionVectors3D = sl::Boolean::eFalse;
            constants.motionVectorsJittered = sl::Boolean::eFalse;
            constants.reset = Reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
            const auto current = DirectX::XMLoadFloat4x4(&CurrentCamera);
            const auto previous = Reset ? current : DirectX::XMLoadFloat4x4(&PreviousCamera);
            DirectX::XMFLOAT4X4 reprojection, inverse;
            DirectX::XMStoreFloat4x4(&reprojection, DirectX::XMMatrixInverse(nullptr, current) * previous);
            DirectX::XMStoreFloat4x4(&inverse,
                                     DirectX::XMMatrixInverse(nullptr, DirectX::XMLoadFloat4x4(&reprojection)));
            constants.clipToPrevClip = SdkMatrix(reprojection);
            constants.prevClipToClip = SdkMatrix(inverse);
            sl::DLSSOptions options{};
            options.mode = SdkMode(Mode);
            options.outputWidth = OutputWidth;
            options.outputHeight = OutputHeight;
            options.colorBuffersHDR = sl::Boolean::eTrue;
            options.alphaUpscalingEnabled = sl::Boolean::eTrue;
            options.useAutoExposure = sl::Boolean::eTrue;
            if (!dlss.Evaluate(viewportId, context, options, constants, Color.Get(), Output.Get(), Depth.Get(),
                               Motion.Get(), Width, Height)) {
                Reset = true;
                return false;
            }
            PreviousCamera = CurrentCamera;
            Reset = false;
            ++Frame;
            for (auto entry = Objects.begin(); entry != Objects.end();) {
                if (entry->second.Frame + 120 < Frame)
                    entry = Objects.erase(entry);
                else
                    ++entry;
            }
            return true;
        }
        /// <summary>Seeds native camera depth from actual color-pass ownership, preserving translucent depth-write
        /// semantics while restoring toon geometry.</summary>
        void SeedNativeDepth(ID3D11DeviceContext *context, ID3D11DepthStencilView *destination,
                             ID3D11ShaderResourceView *sourceDepth) {
            if (!context || !destination || !sourceDepth)
                throw std::invalid_argument(
                    "Native occlusion seeding requires actual color-pass depth and its destination.");
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> targets[8];
            ID3D11RenderTargetView *raw[8]{};
            Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;
            context->OMGetRenderTargets(8, raw, &depth);
            for (unsigned i = 0; i < 8; ++i)
                targets[i].Attach(raw[i]);
            Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthState;
            UINT stencil = 0;
            context->OMGetDepthStencilState(&depthState, &stencil);
            Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster;
            context->RSGetState(&raster);
            D3D11_VIEWPORT viewport{};
            UINT viewportCount = 1;
            context->RSGetViewports(&viewportCount, &viewport);
            context->OMSetRenderTargets(0, nullptr, destination);
            context->OMSetDepthStencilState(SeedDepth.Get(), 0);
            Fullscreen(context, NativeDepthPixel.Get());
            Parameters parameters{};
            parameters.RenderSize = {static_cast<float>(Width), static_cast<float>(Height), Jitter.x, Jitter.y};
            parameters.Presentation = {viewport.Width, viewport.Height, 0, 0};
            Upload(context, parameters);
            auto *view = sourceDepth;
            context->PSSetShaderResources(32, 1, &view);
            context->Draw(3, 0);
            view = nullptr;
            context->PSSetShaderResources(32, 1, &view);
            context->OMSetRenderTargets(8, raw, depth.Get());
            context->OMSetDepthStencilState(depthState.Get(), stencil);
            context->RSSetState(raster.Get());
        }
        /// <summary>Composites fixed-size reconstructed scene radiance with the camera's original display
        /// policy.</summary>
        void Present(ID3D11DeviceContext *context, ID3D11RenderTargetView *destination, const D3D11_VIEWPORT &viewport,
                     bool hdr, float exposure, bool toneMapping, ID3D11ShaderResourceView *aces) {
            Fullscreen(context, PresentPixel.Get());
            context->OMSetRenderTargets(1, &destination, nullptr);
            context->OMSetDepthStencilState(NoDepth.Get(), 0);
            context->OMSetBlendState(CompositeBlend.Get(), nullptr, 0xffffffff);
            context->RSSetViewports(1, &viewport);
            Parameters parameters{};
            parameters.RenderSize = {viewport.Width, viewport.Height, 0, 0};
            parameters.Presentation = {hdr ? 1.0f : 0.0f, toneMapping || hdr ? exposure : -1.0f, viewport.TopLeftX,
                                       viewport.TopLeftY};
            Upload(context, parameters);
            if (DebugMotion) {
                parameters.RenderSize.z = static_cast<float>(Width); parameters.RenderSize.w = static_cast<float>(Height);
                parameters.Presentation.x = -2; Upload(context, parameters);
            }
            auto *motionView = MotionView.Get();
            context->PSSetShaderResources(33, 1, &motionView);
            auto *view = OutputView.Get();
            context->PSSetShaderResources(31, 1, &view);
            context->PSSetShaderResources(29, 1, &aces);
            auto *sampler = Sampler.Get();
            context->PSSetSamplers(10, 1, &sampler);
            context->PSSetSamplers(11, 1, &sampler);
            context->Draw(3, 0);
            view = nullptr;
            context->PSSetShaderResources(31, 1, &view);
            context->PSSetShaderResources(33, 1, &view);
        }
        /// <summary>Reports whether raw motion replaces reconstructed color for this diagnostic launch.</summary>
        bool IsMotionDebugEnabled() const { return DebugMotion; }
        /// <summary>Resets history after a camera discontinuity.</summary>
        void Invalidate() {
            Reset = true;
        }
    };
} // namespace helengine::windows
