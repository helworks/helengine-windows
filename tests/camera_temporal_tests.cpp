#include "platform/windows/win32/win32_camera_temporal_shader.hpp"
#include <DirectXMath.h>
#include <array>
#include <cmath>
#include <cstring>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <wrl/client.h>

namespace helengine::windows {
    /// <summary>Checks real shader motion, deformation, jitter exclusion, alpha and native depth on an offscreen WARP
    /// device.</summary>
    class CameraTemporalTests {
        /// <summary>Owns the software device so validation does not inspect or present any desktop content.</summary>
        Microsoft::WRL::ComPtr<ID3D11Device> Device;
        /// <summary>Executes only these synthetic offscreen commands.</summary>
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> Context;
        /// <summary>Matches the renderer's fixed 32-byte source vertex ABI.</summary>
        struct Vertex {
            float Position[3];
            float Normal[3];
            float Uv[2];
        };
        /// <summary>Matches temporal b7 without depending on generated engine types.</summary>
        struct Constants {
            DirectX::XMFLOAT4X4 Current, Previous;
            float Size[4];
            float Output[4];
        };
        /// <summary>Throws with the original failing Direct3D operation.</summary>
        static void Check(HRESULT result, const char *operation) {
            if (FAILED(result))
                throw std::runtime_error(std::string(operation) + ": " + std::to_string(result));
        }
        /// <summary>Rejects numerical mismatches with the exact tested expectation.</summary>
        static void Near(float actual, float expected, const char *message) {
            if (std::abs(actual - expected) > 0.0001f)
                throw std::runtime_error(std::string(message) + ": " + std::to_string(actual) + " expected " +
                                         std::to_string(expected));
        }
        /// <summary>Compiles the actual shipping source and retains complete HLSL diagnostics on failure.</summary>
        static Microsoft::WRL::ComPtr<ID3DBlob> Compile(const char *entry, const char *profile) {
            Microsoft::WRL::ComPtr<ID3DBlob> code, error;
            const HRESULT result =
                D3DCompile(CameraTemporalShader.data(), CameraTemporalShader.size(), "camera-temporal", nullptr,
                           nullptr, entry, profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &error);
            if (FAILED(result))
                throw std::runtime_error(error ? static_cast<const char *>(error->GetBufferPointer())
                                               : "Temporal shader compile failed");
            return code;
        }
        /// <summary>Creates an immutable or default GPU buffer from explicit authored fixture values.</summary>
        Microsoft::WRL::ComPtr<ID3D11Buffer> MakeBuffer(const void *data, UINT bytes, UINT bind) {
            D3D11_BUFFER_DESC description{};
            description.ByteWidth = bytes;
            description.BindFlags = bind;
            D3D11_SUBRESOURCE_DATA initial{data, 0, 0};
            Microsoft::WRL::ComPtr<ID3D11Buffer> result;
            Check(Device->CreateBuffer(&description, data ? &initial : nullptr, &result), "Create fixture buffer");
            return result;
        }
        /// <summary>Creates one single-sample fixture attachment without a window.</summary>
        Microsoft::WRL::ComPtr<ID3D11Texture2D> Texture(UINT width, UINT height, DXGI_FORMAT format, UINT bind,
                                                        const void *bytes = nullptr, UINT pitch = 0) {
            D3D11_TEXTURE2D_DESC description{};
            description.Width = width;
            description.Height = height;
            description.MipLevels = 1;
            description.ArraySize = 1;
            description.Format = format;
            description.SampleDesc.Count = 1;
            description.BindFlags = bind;
            D3D11_SUBRESOURCE_DATA initial{bytes, pitch, 0};
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
            Check(Device->CreateTexture2D(&description, bytes ? &initial : nullptr, &texture),
                  "Create fixture texture");
            return texture;
        }
        /// <summary>Reads one owned pixel only after its commands complete; no swap-chain capture is
        /// involved.</summary>
        std::array<float, 4> Read(ID3D11Texture2D *texture, UINT components) {
            D3D11_TEXTURE2D_DESC description{};
            texture->GetDesc(&description);
            description.BindFlags = 0;
            description.Usage = D3D11_USAGE_STAGING;
            description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
            Check(Device->CreateTexture2D(&description, nullptr, &staging), "Create fixture readback");
            Context->CopyResource(staging.Get(), texture);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            Check(Context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Read fixture pixel");
            std::array<float, 4> value{};
            std::memcpy(value.data(),
                        static_cast<const unsigned char *>(mapped.pData) + (description.Height / 2) * mapped.RowPitch +
                            (description.Width / 2) * components * sizeof(float),
                        components * sizeof(float));
            Context->Unmap(staging.Get(), 0);
            return value;
        }

        /// <summary>Checks that transparent non-depth-writing panes allow native geometry behind, while opaque
        /// ownership occludes it.</summary>
        void CheckNativeOcclusion() {
            const char *shapeSource = R"(
cbuffer Shape:register(b0) {float4 ShapeData;};
float4 ShapeVS(uint id:SV_VertexID):SV_POSITION {float2 p[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};return float4(p[id],ShapeData.x,1);}
float4 ShapePS(float4 position:SV_POSITION):SV_Target {return float4(ShapeData.y,0,0,1);}
)";
            Microsoft::WRL::ComPtr<ID3DBlob> vertexCode, pixelCode, error;
            Check(D3DCompile(shapeSource, std::strlen(shapeSource), "occlusion-fixture", nullptr, nullptr, "ShapeVS",
                             "vs_5_0", 0, 0, &vertexCode, &error),
                  "Compile occlusion fixture vertex");
            Check(D3DCompile(shapeSource, std::strlen(shapeSource), "occlusion-fixture", nullptr, nullptr, "ShapePS",
                             "ps_5_0", 0, 0, &pixelCode, &error),
                  "Compile occlusion fixture pixel");
            Microsoft::WRL::ComPtr<ID3D11VertexShader> shapeVertex, fullscreen;
            Microsoft::WRL::ComPtr<ID3D11PixelShader> shapePixel, seedPixel;
            Check(Device->CreateVertexShader(vertexCode->GetBufferPointer(), vertexCode->GetBufferSize(), nullptr,
                                             &shapeVertex),
                  "Create occlusion fixture VS");
            Check(Device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(), nullptr,
                                            &shapePixel),
                  "Create occlusion fixture PS");
            const auto fullCode = Compile("FullscreenVS", "vs_5_0"), seedCode = Compile("NativeDepthPS", "ps_5_0");
            Check(Device->CreateVertexShader(fullCode->GetBufferPointer(), fullCode->GetBufferSize(), nullptr,
                                             &fullscreen),
                  "Create occlusion seed VS");
            Check(
                Device->CreatePixelShader(seedCode->GetBufferPointer(), seedCode->GetBufferSize(), nullptr, &seedPixel),
                "Create occlusion seed PS");
            auto sceneDepth =
                Texture(8, 8, DXGI_FORMAT_R32_TYPELESS, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE);
            auto nativeDepth = Texture(16, 16, DXGI_FORMAT_R32_TYPELESS, D3D11_BIND_DEPTH_STENCIL);
            D3D11_DEPTH_STENCIL_VIEW_DESC depthDescription{};
            depthDescription.Format = DXGI_FORMAT_D32_FLOAT;
            depthDescription.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
            Microsoft::WRL::ComPtr<ID3D11DepthStencilView> sceneDepthTarget, nativeDepthTarget;
            Check(Device->CreateDepthStencilView(sceneDepth.Get(), &depthDescription, &sceneDepthTarget),
                  "Create actual scene depth target");
            Check(Device->CreateDepthStencilView(nativeDepth.Get(), &depthDescription, &nativeDepthTarget),
                  "Create native occlusion target");
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = DXGI_FORMAT_R32_FLOAT;
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = 1;
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> sceneDepthView;
            Check(Device->CreateShaderResourceView(sceneDepth.Get(), &view, &sceneDepthView),
                  "Create actual scene depth view");
            auto color = Texture(16, 16, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_RENDER_TARGET);
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> colorTarget;
            Check(Device->CreateRenderTargetView(color.Get(), nullptr, &colorTarget), "Create native occlusion color");
            auto *target = colorTarget.Get();
            D3D11_DEPTH_STENCIL_DESC depthState{};
            depthState.DepthEnable = TRUE;
            depthState.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
            depthState.DepthFunc = D3D11_COMPARISON_LESS;
            Microsoft::WRL::ComPtr<ID3D11DepthStencilState> opaqueDepth, transparentDepth, seedDepth;
            Check(Device->CreateDepthStencilState(&depthState, &opaqueDepth), "Create opaque scene ownership");
            depthState.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            Check(Device->CreateDepthStencilState(&depthState, &transparentDepth),
                  "Create translucent scene ownership");
            depthState.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
            depthState.DepthFunc = D3D11_COMPARISON_ALWAYS;
            Check(Device->CreateDepthStencilState(&depthState, &seedDepth), "Create native seeding ownership");
            float shapeData[] = {0.25f, 0.3f, 0, 0};
            auto shape = MakeBuffer(shapeData, sizeof(shapeData), D3D11_BIND_CONSTANT_BUFFER);
            auto *shapeBuffer = shape.Get();
            Constants constants{};
            constants.Size[0] = constants.Size[1] = 8;
            constants.Output[0] = constants.Output[1] = 16;
            auto temporal = MakeBuffer(&constants, sizeof(constants), D3D11_BIND_CONSTANT_BUFFER);
            auto *temporalBuffer = temporal.Get();
            const float zero[4]{};
            for (unsigned opaque = 0; opaque < 2; ++opaque) {
                ID3D11ShaderResourceView *empty = nullptr;
                Context->PSSetShaderResources(32, 1, &empty);
                Context->ClearDepthStencilView(sceneDepthTarget.Get(), D3D11_CLEAR_DEPTH, 1, 0);
                Context->OMSetRenderTargets(0, nullptr, sceneDepthTarget.Get());
                Context->OMSetDepthStencilState(opaque ? opaqueDepth.Get() : transparentDepth.Get(), 0);
                D3D11_VIEWPORT sourceViewport{0, 0, 8, 8, 0, 1};
                Context->RSSetViewports(1, &sourceViewport);
                Context->IASetInputLayout(nullptr);
                Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                Context->VSSetShader(shapeVertex.Get(), nullptr, 0);
                Context->PSSetShader(shapePixel.Get(), nullptr, 0);
                Context->VSSetConstantBuffers(0, 1, &shapeBuffer);
                Context->PSSetConstantBuffers(0, 1, &shapeBuffer);
                shapeData[0] = 0.25f;
                Context->UpdateSubresource(shape.Get(), 0, nullptr, shapeData, 0, 0);
                Context->Draw(3, 0);
                Context->OMSetRenderTargets(0, nullptr, nativeDepthTarget.Get());
                Context->OMSetDepthStencilState(seedDepth.Get(), 0);
                D3D11_VIEWPORT destinationViewport{0, 0, 16, 16, 0, 1};
                Context->RSSetViewports(1, &destinationViewport);
                Context->VSSetShader(fullscreen.Get(), nullptr, 0);
                Context->PSSetShader(seedPixel.Get(), nullptr, 0);
                auto *source = sceneDepthView.Get();
                Context->PSSetShaderResources(32, 1, &source);
                Context->VSSetConstantBuffers(7, 1, &temporalBuffer);
                Context->PSSetConstantBuffers(7, 1, &temporalBuffer);
                Context->Draw(3, 0);
                Context->ClearRenderTargetView(colorTarget.Get(), zero);
                Context->OMSetRenderTargets(1, &target, nativeDepthTarget.Get());
                Context->OMSetDepthStencilState(opaqueDepth.Get(), 0);
                Context->VSSetShader(shapeVertex.Get(), nullptr, 0);
                Context->PSSetShader(shapePixel.Get(), nullptr, 0);
                shapeData[0] = 0.5f;
                shapeData[1] = 1;
                Context->UpdateSubresource(shape.Get(), 0, nullptr, shapeData, 0, 0);
                Context->Draw(3, 0);
                Near(Read(color.Get(), 4)[0], opaque ? 0.0f : 1.0f,
                     opaque ? "Opaque scene blocks native geometry behind"
                            : "Transparent non-depth-writing scene preserves native geometry behind");
            }
        }

      public:
        /// <summary>Creates a deterministic offscreen WARP context and no application windows.</summary>
        CameraTemporalTests() {
            D3D_FEATURE_LEVEL level{};
            Check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &Device,
                                    &level, &Context),
                  "Create WARP device");
        }
        /// <summary>Checks previous-minus-current UV signs using independent rigid and deformed geometry plus nonzero
        /// jitter.</summary>
        void Run() {
            const auto motionVS = Compile("MotionVS", "vs_5_0"), motionPS = Compile("MotionPS", "ps_5_0"),
                       fullscreenVS = Compile("FullscreenVS", "vs_5_0"), depthPS = Compile("NativeDepthPS", "ps_5_0"),
                       presentPS = Compile("PresentPS", "ps_5_0");
            Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex, fullscreen;
            Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel, depthPixel, present;
            Check(Device->CreateVertexShader(motionVS->GetBufferPointer(), motionVS->GetBufferSize(), nullptr, &vertex),
                  "Create motion VS");
            Check(Device->CreateVertexShader(fullscreenVS->GetBufferPointer(), fullscreenVS->GetBufferSize(), nullptr,
                                             &fullscreen),
                  "Create fullscreen VS");
            Check(Device->CreatePixelShader(motionPS->GetBufferPointer(), motionPS->GetBufferSize(), nullptr, &pixel),
                  "Create motion PS");
            Check(
                Device->CreatePixelShader(depthPS->GetBufferPointer(), depthPS->GetBufferSize(), nullptr, &depthPixel),
                "Create native depth PS");
            Check(
                Device->CreatePixelShader(presentPS->GetBufferPointer(), presentPS->GetBufferSize(), nullptr, &present),
                "Create present PS");
            const D3D11_INPUT_ELEMENT_DESC elements[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"PREVIOUSPOSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0}};
            Microsoft::WRL::ComPtr<ID3D11InputLayout> layout;
            Check(Device->CreateInputLayout(elements, 3, motionVS->GetBufferPointer(), motionVS->GetBufferSize(),
                                            &layout),
                  "Create motion layout");
            D3D11_RASTERIZER_DESC raster{};
            raster.FillMode = D3D11_FILL_SOLID;
            raster.CullMode = D3D11_CULL_NONE;
            raster.DepthClipEnable = TRUE;
            Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterizer;
            Check(Device->CreateRasterizerState(&raster, &rasterizer), "Create fixture rasterizer");
            Context->RSSetState(rasterizer.Get());
            const Vertex vertices[] = {{{-1, -1, 0.5f}, {0, 0, 1}, {0, 0}},
                                       {{0, 1, 0.5f}, {0, 0, 1}, {0.5f, 1}},
                                       {{1, -1, 0.5f}, {0, 0, 1}, {1, 0}}};
            auto current = MakeBuffer(vertices, sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
            auto previous = MakeBuffer(vertices, sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
            const float white[] = {1, 1, 1, 1};
            auto base = MakeBuffer(white, sizeof(white), D3D11_BIND_CONSTANT_BUFFER);
            auto *baseBuffer = base.Get();
            Context->PSSetConstantBuffers(3, 1, &baseBuffer);
            auto whiteTexture = Texture(1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_SHADER_RESOURCE, white, 16);
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> whiteView;
            Check(Device->CreateShaderResourceView(whiteTexture.Get(), nullptr, &whiteView), "Create fixture diffuse");
            auto *diffuse = whiteView.Get();
            Context->PSSetShaderResources(0, 1, &diffuse);
            D3D11_SAMPLER_DESC sampler{};
            sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sampler.MaxLOD = D3D11_FLOAT32_MAX;
            Microsoft::WRL::ComPtr<ID3D11SamplerState> sampling;
            Check(Device->CreateSamplerState(&sampler, &sampling), "Create fixture sampler");
            auto *samplerState = sampling.Get();
            Context->PSSetSamplers(0, 1, &samplerState);
            auto target = Texture(16, 16, DXGI_FORMAT_R32G32_FLOAT, D3D11_BIND_RENDER_TARGET);
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> targetView;
            Check(Device->CreateRenderTargetView(target.Get(), nullptr, &targetView), "Create fixture motion target");
            auto *renderTarget = targetView.Get();
            Context->OMSetRenderTargets(1, &renderTarget, nullptr);
            Constants constants{};
            DirectX::XMStoreFloat4x4(&constants.Current, DirectX::XMMatrixIdentity());
            DirectX::XMStoreFloat4x4(&constants.Previous,
                                     DirectX::XMMatrixTranspose(DirectX::XMMatrixTranslation(-0.2f, 0.2f, 0)));
            constants.Size[0] = constants.Size[1] = 16;
            constants.Size[2] = 0.25f;
            constants.Size[3] = -0.25f;
            auto parameters = MakeBuffer(&constants, sizeof(constants), D3D11_BIND_CONSTANT_BUFFER);
            auto *buffer = parameters.Get();
            Context->VSSetConstantBuffers(7, 1, &buffer);
            Context->PSSetConstantBuffers(7, 1, &buffer);
            D3D11_VIEWPORT viewport{0, 0, 16, 16, 0, 1};
            Context->RSSetViewports(1, &viewport);
            ID3D11Buffer *streams[] = {current.Get(), previous.Get()};
            UINT stride[] = {32, 32}, offset[] = {0, 0};
            Context->IASetVertexBuffers(0, 2, streams, stride, offset);
            Context->IASetInputLayout(layout.Get());
            Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            Context->VSSetShader(vertex.Get(), nullptr, 0);
            Context->PSSetShader(pixel.Get(), nullptr, 0);
            Context->Draw(3, 0);
            auto motion = Read(target.Get(), 2);
            Near(motion[0], -0.1f, "Rigid X previous-current UV");
            Near(motion[1], -0.1f, "Rigid Y screen sign");
            Vertex deformed[3];
            std::memcpy(deformed, vertices, sizeof(vertices));
            for (auto &point : deformed)
                point.Position[0] += 0.4f;
            Context->UpdateSubresource(previous.Get(), 0, nullptr, deformed, 0, 0);
            Context->Draw(3, 0);
            motion = Read(target.Get(), 2);
            Near(motion[0], 0.1f, "Animated previous vertices affect motion");
            Near(motion[1], -0.1f, "Jitter excluded from deformation motion");
            const float transparent[] = {1, 1, 1, 0};
            Context->UpdateSubresource(base.Get(), 0, nullptr, transparent, 0, 0);
            const float sentinel[] = {0.7f, 0.8f, 0, 0};
            Context->ClearRenderTargetView(targetView.Get(), sentinel);
            Context->Draw(3, 0);
            motion = Read(target.Get(), 2);
            Near(motion[0], 0.7f, "Transparent material cannot own motion");
            std::array<float, 64> depthData;
            depthData.fill(0.375f);
            auto depthSource =
                Texture(8, 8, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE, depthData.data(), 8 * sizeof(float));
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> depthSourceView;
            Check(Device->CreateShaderResourceView(depthSource.Get(), nullptr, &depthSourceView),
                  "Create depth source view");
            auto depthDestination = Texture(16, 16, DXGI_FORMAT_R32_TYPELESS, D3D11_BIND_DEPTH_STENCIL);
            D3D11_DEPTH_STENCIL_VIEW_DESC depthDescription{};
            depthDescription.Format = DXGI_FORMAT_D32_FLOAT;
            depthDescription.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
            Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depthView;
            Check(Device->CreateDepthStencilView(depthDestination.Get(), &depthDescription, &depthView),
                  "Create native depth fixture");
            D3D11_DEPTH_STENCIL_DESC depthState{};
            depthState.DepthEnable = TRUE;
            depthState.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
            depthState.DepthFunc = D3D11_COMPARISON_ALWAYS;
            Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthWrite;
            Check(Device->CreateDepthStencilState(&depthState, &depthWrite), "Create depth seed state");
            Context->OMSetDepthStencilState(depthWrite.Get(), 0);
            Context->OMSetRenderTargets(0, nullptr, depthView.Get());
            Context->IASetInputLayout(nullptr);
            Context->VSSetShader(fullscreen.Get(), nullptr, 0);
            Context->PSSetShader(depthPixel.Get(), nullptr, 0);
            auto *source = depthSourceView.Get();
            Context->PSSetShaderResources(32, 1, &source);
            constants.Size[0] = constants.Size[1] = 8;
            constants.Output[0] = constants.Output[1] = 16;
            Context->UpdateSubresource(parameters.Get(), 0, nullptr, &constants, 0, 0);
            Context->Draw(3, 0);
            Near(Read(depthDestination.Get(), 1)[0], 0.375f, "Native depth retains 3D scene occlusion");
            const float premultiplied[] = {0.1f, 0.2f, 0.3f, 0.5f};
            auto reconstructed =
                Texture(1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_SHADER_RESOURCE, premultiplied, 16);
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> reconstructedView;
            Check(Device->CreateShaderResourceView(reconstructed.Get(), nullptr, &reconstructedView),
                  "Create reconstructed alpha fixture");
            auto color = Texture(16, 16, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_BIND_RENDER_TARGET);
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> colorTarget;
            Check(Device->CreateRenderTargetView(color.Get(), nullptr, &colorTarget), "Create alpha destination");
            renderTarget = colorTarget.Get();
            Context->OMSetRenderTargets(1, &renderTarget, nullptr);
            depthState.DepthEnable = FALSE;
            Microsoft::WRL::ComPtr<ID3D11DepthStencilState> noDepth;
            Check(Device->CreateDepthStencilState(&depthState, &noDepth), "Create composition depth");
            Context->OMSetDepthStencilState(noDepth.Get(), 0);
            Context->PSSetShader(present.Get(), nullptr, 0);
            source = reconstructedView.Get();
            Context->PSSetShaderResources(31, 1, &source);
            Context->PSSetSamplers(10, 1, &samplerState);
            constants.Size[0] = constants.Size[1] = 16;
            constants.Output[0] = 0;
            constants.Output[1] = -1;
            Context->UpdateSubresource(parameters.Get(), 0, nullptr, &constants, 0, 0);
            Context->Draw(3, 0);
            auto result = Read(color.Get(), 4);
            for (unsigned index = 0; index < 4; ++index)
                Near(result[index], premultiplied[index], "Premultiplied alpha presentation");
            // The real ACES LUT already stores encoded SDR output; this constant LUT makes accidental double transfer
            // measurable.
            const float encodedLut[] = {0.25f, 0.5f, 0.75f, 1};
            D3D11_TEXTURE3D_DESC lutDescription{};
            lutDescription.Width = lutDescription.Height = lutDescription.Depth = 1;
            lutDescription.MipLevels = 1;
            lutDescription.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            lutDescription.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA lutData{encodedLut, 16, 16};
            Microsoft::WRL::ComPtr<ID3D11Texture3D> lut;
            Check(Device->CreateTexture3D(&lutDescription, &lutData, &lut), "Create encoded SDR fixture LUT");
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> lutView;
            Check(Device->CreateShaderResourceView(lut.Get(), nullptr, &lutView),
                  "Create encoded SDR fixture LUT view");
            source = lutView.Get();
            Context->PSSetShaderResources(29, 1, &source);
            Context->PSSetSamplers(11, 1, &samplerState);
            constants.Output[1] = 1;
            Context->UpdateSubresource(parameters.Get(), 0, nullptr, &constants, 0, 0);
            Context->Draw(3, 0);
            result = Read(color.Get(), 4);
            Near(result[0], 0.125f, "SDR LUT red receives exactly one transfer");
            Near(result[1], 0.25f, "SDR LUT green receives exactly one transfer");
            Near(result[2], 0.375f, "SDR LUT blue receives exactly one transfer");
            Near(result[3], 0.5f, "SDR alpha remains independent of display encoding");
            CheckNativeOcclusion();
            std::cout << "PASS: rigid/deformed velocity, jitter exclusion, transparent motion, native depth, "
                         "premultiplied alpha, transparent/opaque native occlusion, single SDR transfer; WARP offscreen\n";
        }
    };
} // namespace helengine::windows
int main() {
    try {
        helengine::windows::CameraTemporalTests tests;
        tests.Run();
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
