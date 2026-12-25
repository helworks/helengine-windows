#include "platform/windows/win32/win32_render_bridge.hpp"
#if __has_include("RenderManager2D.hpp")
#include "platform/windows/win32/win32_skinning_bridge.hpp"
#endif
#include "platform/windows/win32/win32_camera_temporal_pass.hpp"
#include "platform/windows/directx11/directx11_material_texture_batch.hpp"
#include "platform/windows/directx11/directx11_raw_texture_upload.hpp"

#include <d3dcompiler.h>
#if __has_include("ITextureReadbackOperation.hpp")
#include "platform/windows/win32/win32_texture_readback.hpp"
#endif
#include "platform/windows/win32/win32_shadow_shader_source.hpp"
#include "platform/windows/win32/win32_shadow_rasterizer_state.hpp"

#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>
#include <stdexcept>
#include <unordered_set>
#include <vector>

#include "MaterialLayoutBuilder.hpp"
#if __has_include("PaintMaterialLayoutFactory.hpp")
#include "PaintMaterialLayoutFactory.hpp"
#endif
#include "platform/windows/directx11/directx11_bootstrap.hpp"
#include "platform/windows/directx11/directx11_output_color_shader.hpp"
#include "platform/windows/win32/win32_ui_output_shader.hpp"
#include "platform/windows/runtime/runtime_render_diagnostics.hpp"
#include "platform/windows/runtime/windows_tracy_profiler.hpp"

#if __has_include("CameraRenderSettings.hpp")
#include "Batch2DGeometry.hpp"
#include "BuiltInMaterialIds.hpp"
#if __has_include("BoxCollider3DComponent.hpp")
#include "BoxCollider3DComponent.hpp"
#endif
#include "CameraRenderSettings.hpp"
#include "Entity.hpp"
#if __has_include("TextMeshComponent.hpp")
#include "TextMeshComponent.hpp"
#endif
#include "DirectionalLightComponent.hpp"
#include "FontInfo.hpp"
#if __has_include("FontAssetBinarySerializer.hpp")
#include "FontAssetBinarySerializer.hpp"
#endif
#include "IUiEnvironmentBackend.hpp"
#include "IRenderQueue2D.hpp"
#include "IRenderQueue3D.hpp"
#include "RenderList3D.hpp"
#include "LightComponent.hpp"
#include "LightDirectionUtility.hpp"
#if __has_include("ModelSubmeshResolver.hpp")
#include "ModelSubmeshResolver.hpp"
#endif
#if __has_include("MaterialPropertyBlock.hpp")
#include "MaterialPropertyBlock.hpp"
#endif
#include "MaterialLayoutBinding.hpp"
#include "MaterialRenderState.hpp"
#include "MaterialCullMode.hpp"
#include "MaterialBlendMode.hpp"
#include "MaterialTextureSampling.hpp"
#include "RuntimeMaterialLightingModel.hpp"
#include "MaterialLayoutBindings.hpp"
#if __has_include("MaterialConstantBufferAsset.hpp")
#include "MaterialConstantBufferAsset.hpp"
#endif
#include "PointLightComponent.hpp"
#include "platform/windows/win32/win32_point_shadow_layout.hpp"
#if __has_include("RuntimeDiagnosticsService.hpp")
#include "RuntimeDiagnosticsService.hpp"
#endif
#include "ObjectManager.hpp"
#if __has_include("ModelPrimitiveTopology.hpp")
#include "ModelPrimitiveTopology.hpp"
#endif
#include "RuntimeSceneLoadService.hpp"
#if __has_include("RigidBody3DComponent.hpp")
#include "RigidBody3DComponent.hpp"
#endif
#if __has_include("RuntimeSubmesh.hpp")
#include "RuntimeSubmesh.hpp"
#endif
#if __has_include("RuntimeSceneAssetReferenceResolver.hpp")
#include "RuntimeSceneAssetReferenceResolver.hpp"
#endif
#if __has_include("ShaderBinaryAsset.hpp")
#include "ShaderBinaryAsset.hpp"
#endif
#include "ShaderProgramAsset.hpp"
#include "runtime/native_exceptions.hpp"
#if __has_include("ShaderRuntimeMaterialLoader.hpp")
#include "ShaderRuntimeMaterialLoader.hpp"
#endif
#if __has_include("ShaderRuntimeMaterialAccess.hpp")
#include "ShaderRuntimeMaterialAccess.hpp"
#endif
#if __has_include("ShaderVertexElementAsset.hpp")
#include "ShaderVertexElementAsset.hpp"
#endif
#include "SpotLightComponent.hpp"
#if __has_include("StandardMaterialTextureBindingDefaults.hpp")
#include "StandardMaterialTextureBindingDefaults.hpp"
#endif
#if __has_include("TextureUtils.hpp")
#include "TextureUtils.hpp"
#endif
#endif

#if __has_include("RenderCommandListBuilder2D.hpp")
#include "RenderCommand2DType.hpp"
#include "RenderCommandList2D.hpp"
#include "RenderCommandListBuilder2D.hpp"
#endif

#if __has_include("BoxCollider3DComponent.hpp") && __has_include("RigidBody3DComponent.hpp")
#define HE_WINDOWS_HAS_RUNTIME_PHYSICS_DEBUG_TYPES 1
#else
#define HE_WINDOWS_HAS_RUNTIME_PHYSICS_DEBUG_TYPES 0
#endif

namespace helengine::windows {
#if __has_include("RenderManager2D.hpp")
    namespace {
        /// Tracks whether one diagnostic render snapshot has already been written.
        bool HasWrittenRenderSnapshot = false;

        /// Counts logged 3D draw visits for the first snapshot frame.
        int Logged3DVisitCount = 0;

        /// Maximum number of 3D draw visits captured in the first-frame snapshot.
        constexpr int MaxLogged3DVisitCount = 8;

        /// Resolves the number of draw ranges that should be submitted for one runtime model.
        int32_t ResolveRuntimeSubmeshCount(RuntimeModel* model) {
            if (model == nullptr) {
                return 0;
            }

            Array<RuntimeSubmesh*>* submeshes = model->get_Submeshes();
            return submeshes != nullptr && submeshes->Length > 0
                ? submeshes->Length
                : 1;
        }

        /// Resolves one runtime submesh when present; otherwise returns null to signal a whole-model fallback draw.
        RuntimeSubmesh* ResolveRuntimeSubmesh(RuntimeModel* model, int32_t submeshIndex) {
            if (model == nullptr || submeshIndex < 0) {
                return nullptr;
            }

            Array<RuntimeSubmesh*>* submeshes = model->get_Submeshes();
            if (submeshes == nullptr || submeshes->Length == 0 || submeshIndex >= submeshes->Length) {
                return nullptr;
            }

            return (*submeshes)[submeshIndex];
        }

        /// Resolves the runtime material bound to one submesh slot, falling back to slot zero when needed.
        RuntimeMaterial* ResolveRuntimeMaterialForSubmesh(Array<RuntimeMaterial*>* materials, int32_t submeshIndex) {
            if (materials == nullptr || materials->Length == 0) {
                return nullptr;
            }
            if (submeshIndex >= 0 && submeshIndex < materials->Length) {
                return (*materials)[submeshIndex];
            }

            return (*materials)[0];
        }

        /// Maps one runtime submesh topology to the corresponding Direct3D primitive topology.
        D3D11_PRIMITIVE_TOPOLOGY ResolveDirectXTopology(RuntimeSubmesh* submesh) {
            if (submesh == nullptr) {
                return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            }

            switch (submesh->get_PrimitiveTopology()) {
                case ModelPrimitiveTopology::LineList:
                    return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
                case ModelPrimitiveTopology::TriangleList:
                default:
                    return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            }
        }

        /// Returns whether one runtime submesh should participate in triangle-only shadow passes.
        bool UsesTriangleTopology(RuntimeSubmesh* submesh) {
            return submesh == nullptr || submesh->get_PrimitiveTopology() == ModelPrimitiveTopology::TriangleList;
        }

        /// Resolves the first element offset for one runtime submesh draw.
        int32_t ResolveRuntimeSubmeshStart(RuntimeSubmesh* submesh) {
            if (submesh == nullptr) {
                return 0;
            }

            return std::max(submesh->get_IndexStart(), 0);
        }

        /// Resolves the number of elements that should be drawn for one runtime submesh.
        int32_t ResolveRuntimeSubmeshElementCount(RuntimeSubmesh* submesh, const Win32RuntimeModel* model) {
            if (submesh != nullptr && submesh->get_IndexCount() > 0) {
                return submesh->get_IndexCount();
            }
            if (model == nullptr) {
                return 0;
            }

            return model->IndexBuffer && model->IndexCount > 0
                ? static_cast<int32_t>(model->IndexCount)
                : static_cast<int32_t>(model->VertexCount);
        }

        /// Tracks whether one native 2D summary has already been written.
        bool HasWritten2DSummary = false;

        /// Tracks whether one native 2D draw call has already been written.
        bool HasWritten2DDraw = false;

        /// Tracks whether the directional-shadow plaza tower face-view probe has already been written.
        bool HasWrittenPlazaTowerViewDebug = false;

        /// Tracks whether the ground-cube probe ground transform has already been written.
        bool HasWrittenGroundCubeProbeGroundDebug = false;

        /// Tracks whether the ground-cube probe cube transform has already been written.
        bool HasWrittenGroundCubeProbeCubeDebug = false;

        /// Counts probe-ground submissions written to diagnostics so the trace stays bounded.
        int GroundCubeProbeGroundDebugCount = 0;

        /// Counts probe-cube submissions written to diagnostics so the trace stays bounded.
        int GroundCubeProbeCubeDebugCount = 0;

        /// Stores one tracked dynamic unit-cube probe entry.
        struct ProbeCubeDebugSlot {
            Entity* EntityValue = nullptr;
            int FrameCount = 0;
        };

        /// Maximum number of dynamic unit cubes tracked by the probe diagnostics.
        constexpr int MaxProbeCubeDebugSlotCount = 4;

        /// Maximum number of frames logged for each tracked dynamic unit cube.
        constexpr int MaxProbeCubeDebugFrameCount = 120;

        /// Tracks the specific runtime entity instances chosen as the probed dynamic unit cubes.
        std::array<ProbeCubeDebugSlot, MaxProbeCubeDebugSlotCount> ProbeCubeDebugSlots {};

        /// Counts 2D visitor dispatches for the first logged frame.
        int Logged2DVisitCount = 0;

        /// Counts 2D rounded-rect draws for the first logged frame.
        int Logged2DRectCount = 0;

        /// Counts 2D text draws for the first logged frame.
        int Logged2DTextCount = 0;

        /// Counts 2D sprite draws for the first logged frame.
        int Logged2DSpriteCount = 0;

        /// Counts text draws that returned before issuing any glyph quads.
        int Logged2DTextEarlyReturnCount = 0;

        /// Tracks generated identifiers for embedded runtime textures that do not carry an authored asset id.
        uint64_t GeneratedTextureResourceId = 0;

        /// Caches uploaded textures so both the texture loader and material binder resolve the same GPU resources.
        std::unordered_map<std::string, std::unique_ptr<Win32TextureResource>> TextureResources;

        /// Associates each runtime texture with its exact uploaded resource so foreign objects cannot reuse an id.
        std::unordered_map<RuntimeTexture*, Win32TextureResource*> RuntimeTextureResourceOwners;

        /// Tracks runtime texture ids owned by engine-wide helper caches rather than by a scene.
        std::unordered_set<std::string> EngineOwnedTextureResourceIds;

        /// Packs one mesh vertex into the fixed Windows DirectX11 bridge layout.
        struct Win32VertexPositionNormalUV {
            DirectX::XMFLOAT3 Position;
            DirectX::XMFLOAT3 Normal;
            DirectX::XMFLOAT2 UV;
        };

        /// Stores the transform constants consumed by the fixed Windows DirectX11 bridge shader.
        struct Win32TransformConstants {
            DirectX::XMFLOAT4X4 World;
            DirectX::XMFLOAT4X4 WorldViewProjection;
            DirectX::XMFLOAT4X4 WorldNormal;
            DirectX::XMFLOAT4 CameraPosition;
            DirectX::XMFLOAT4 MaterialFlags;
            DirectX::XMFLOAT4 LightDirection;
            DirectX::XMFLOAT4 LightColor;
            DirectX::XMFLOAT4 AmbientColor;
            DirectX::XMFLOAT4 SpecularColor;
            DirectX::XMFLOAT4 MaterialParameters;
        };

        /// Stores one packed forward-light slot matching the built-in Windows forward shader contract.
        struct Win32ForwardLightSlotConstants {
            DirectX::XMFLOAT4 ColorAndType;
            DirectX::XMFLOAT4 DirectionAndShadow;
            DirectX::XMFLOAT4 PositionAndRange;
            DirectX::XMFLOAT4 SpotAngles;
        };

        /// Stores the packed forward-light constant buffer consumed by built-in scene shaders.
        struct Win32ForwardLightConstants {
            DirectX::XMFLOAT4 AmbientLightColor;
            DirectX::XMFLOAT4 LightMetadata;
            Win32ForwardLightSlotConstants Light0;
            Win32ForwardLightSlotConstants Light1;
            Win32ForwardLightSlotConstants Light2;
            Win32ForwardLightSlotConstants Light3;
        };

        static_assert(offsetof(Win32ForwardLightConstants, AmbientLightColor) == 0, "Ambient-light color must remain the first forward-light field.");
        static_assert(offsetof(Win32ForwardLightConstants, LightMetadata) == sizeof(DirectX::XMFLOAT4), "Forward-light metadata must remain immediately after the ambient-light color.");

        /// Stores one packed shadow slot matching the built-in Windows forward shader contract.
        struct Win32ShadowLightSlotConstants {
            DirectX::XMFLOAT4 AtlasRect;
            DirectX::XMFLOAT4 Metadata;
            DirectX::XMFLOAT4X4 WorldToShadowClip;
        };

        /// Stores the packed shadow constant buffer consumed by built-in scene shaders.
        struct Win32ShadowConstants {
            DirectX::XMFLOAT4 ShadowMetadata;
            Win32ShadowLightSlotConstants Light0;
            Win32ShadowLightSlotConstants Light1;
            Win32ShadowLightSlotConstants Light2;
            Win32ShadowLightSlotConstants Light3;
            /// <summary>Appends the second ink projection without changing the legacy 400-byte prefix.</summary>
            DirectX::XMFLOAT4X4 CascadeWorldToShadowClip;
            /// <summary>Stores the far tile offset and scale in the shared horizontal atlas.</summary>
            DirectX::XMFLOAT4 CascadeAtlasRect;
            /// <summary>Measures positive original scene-camera depth for all presentation and cube views.</summary>
            DirectX::XMFLOAT4 CascadeDepthPlane;
            /// <summary>Stores near, split, far depths and the active cascade count.</summary>
            DirectX::XMFLOAT4 CascadeDepths;
            /// <summary>Stores six perspective transforms per packed forward light for ink point shadows.</summary>
            std::array<DirectX::XMFLOAT4X4,24> PointShadowMatrices;
        };

        /// Stores the transform constants consumed by the directional shadow depth pass.
        struct Win32ShadowTransformConstants {
            DirectX::XMFLOAT4X4 WorldViewProjection;
        };

        // The GPU contract remains IEEE32 even when the engine's Real policy is binary64.
        static_assert(sizeof(Win32VertexPositionNormalUV) == 32);
        static_assert(sizeof(Win32TransformConstants) == 304);
        static_assert(sizeof(Win32ForwardLightSlotConstants) == 64);
        static_assert(sizeof(Win32ForwardLightConstants) == 288);
        static_assert(sizeof(Win32ShadowLightSlotConstants) == 96);
        static_assert(offsetof(Win32ShadowConstants, CascadeWorldToShadowClip) == 400);
        static_assert(sizeof(Win32ShadowConstants) == 2048);
        static_assert(sizeof(Win32ShadowTransformConstants) == 64);

        /// Stores the fixed resolution used by the first native directional shadow map.
        constexpr UINT DirectionalShadowMapResolution = 2048;

        /// Minimum directional shadow distance used by the native player so zero or invalid authored shadow distances still produce a valid shadow volume.
        constexpr float MinimumDirectionalShadowDistance = 1.0f;

        /// Stores the fraction of the authored shadow distance used to focus directional shadow coverage ahead of the camera.
        constexpr float DirectionalShadowFocusDistanceFactor = 0.5f;


        /// Built-in generated model id used by the infinite-thin ground plane primitive.
        constexpr const char* BuiltInPlaneModelId = "engine:model:plane";

        /// Number of vertices reserved for the reusable 2D dynamic quad buffer.
        constexpr UINT QuadVertexBufferVertexCapacity = 4096U;

        /// Engine-managed shadow-atlas texture binding name used by the built-in forward shader.
        constexpr const char* ShadowAtlasTextureBindingName = "shadowAtlasTexture";

        /// Engine-managed point-shadow texture binding names used by the built-in forward shader.
        constexpr const char* PointShadowTextureBindingName0 = "pointShadowTexture0";
        constexpr const char* PointShadowTextureBindingName1 = "pointShadowTexture1";
        constexpr const char* PointShadowTextureBindingName2 = "pointShadowTexture2";
        constexpr const char* PointShadowTextureBindingName3 = "pointShadowTexture3";

        /// Unified texture-slot shift used by the shared shader binding policy before native backends remap slots back to DirectX11 registers.
        constexpr int32_t MaterialTextureUnifiedSlotShift = 100;

        /// Number of pixel-shader texture slots proactively cleared before each material rebind so stale resources do not bleed between materials.

        bool LoggedGeneratedCubeMeshData = false;

        /// Vertex shader used by the first native 3D Windows pass.
        constexpr const char* VertexShaderSource = R"(
cbuffer TransformBuffer : register(b0) {
    float4x4 World;
    float4x4 WorldViewProjection;
    float4x4 WorldNormal;
    float4 CameraPosition;
    float4 MaterialFlags;
    float4 LightDirection;
    float4 LightColor;
    float4 AmbientColor;
    float4 SpecularColor;
    float4 MaterialParameters;
};

struct VSInput {
    float3 Position : POSITION;
    float3 Normal : NORMAL;
    float2 UV : TEXCOORD0;
};

struct PSInput {
    float4 Position : SV_POSITION;
    float3 WorldPosition : TEXCOORD0;
    float3 WorldNormal : TEXCOORD1;
};

PSInput VSMain(VSInput input) {
    PSInput output;
    float4 worldPosition = mul(float4(input.Position, 1.0f), World);
    float4 worldNormal = mul(float4(input.Normal, 0.0f), WorldNormal);
    output.Position = mul(float4(input.Position, 1.0f), WorldViewProjection);
    output.WorldPosition = worldPosition.xyz;
    output.WorldNormal = normalize(worldNormal.xyz);
    return output;
}
)";

        /// Pixel shader used by the first native 3D Windows pass.
        const std::string PixelShaderSource = DirectX11OutputUiShader+R"(
cbuffer TransformBuffer : register(b0) {
    float4x4 World;
    float4x4 WorldViewProjection;
    float4x4 WorldNormal;
    float4 CameraPosition;
    float4 MaterialFlags;
    float4 Padding0;
    float4 Padding1;
    float4 Padding2;
    float4 Padding3;
};

cbuffer ForwardLightBuffer : register(b1) {
    float4 LightMetadata;
    float4 Light0ColorAndType;
    float4 Light0DirectionAndShadow;
    float4 Light0PositionAndRange;
    float4 Light0SpotAngles;
    float4 Light1ColorAndType;
    float4 Light1DirectionAndShadow;
    float4 Light1PositionAndRange;
    float4 Light1SpotAngles;
    float4 Light2ColorAndType;
    float4 Light2DirectionAndShadow;
    float4 Light2PositionAndRange;
    float4 Light2SpotAngles;
    float4 Light3ColorAndType;
    float4 Light3DirectionAndShadow;
    float4 Light3PositionAndRange;
    float4 Light3SpotAngles;
};

cbuffer ShadowBuffer : register(b2) {
    float4 ShadowMetadata;
    float4 ShadowLight0AtlasRect;
    float4 ShadowLight0Metadata;
    float4x4 ShadowLight0WorldToShadowClip;
    float4 ShadowLight1AtlasRect;
    float4 ShadowLight1Metadata;
    float4x4 ShadowLight1WorldToShadowClip;
    float4 ShadowLight2AtlasRect;
    float4 ShadowLight2Metadata;
    float4x4 ShadowLight2WorldToShadowClip;
    float4 ShadowLight3AtlasRect;
    float4 ShadowLight3Metadata;
    float4x4 ShadowLight3WorldToShadowClip;
    float4x4 CascadeWorldToShadowClip;
    float4 CascadeAtlasRect;
    float4 CascadeDepthPlane;
    float4 CascadeDepths;
    float4x4 PointShadowMatrices[24];
};

cbuffer BaseColorBuffer : register(b3) {
    float4 baseColor;
};

Texture2D ShadowAtlasTexture : register(t1);
SamplerState ShadowAtlasSampler : register(s1);

struct PSInput {
    float4 Position : SV_POSITION;
    float3 WorldPosition : TEXCOORD0;
    float3 WorldNormal : TEXCOORD1;
};

// Compare against the receiver plane at the loaded texel center instead of displacing caster slopes.
// World derivatives precede cascade selection so adjacent pixels may select different matrices safely.
float2 HardShadowReceiverPlane(float3 worldDx,float3 worldDy,float4 clip,float4x4 shadowTransform,float4 rect,float2 atlasUv,float2 centerUv,float2 texel) {
    float3 ndc=clip.xyz/clip.w;
    float4 clipDx=mul(float4(worldDx,0),shadowTransform),clipDy=mul(float4(worldDy,0),shadowTransform);
    float3 ndcDx=(clipDx.xyz-ndc*clipDx.w)/clip.w,ndcDy=(clipDy.xyz-ndc*clipDy.w)/clip.w;
    float2 uvDx=ndcDx.xy*float2(0.5,-0.5)*rect.zw,uvDy=ndcDy.xy*float2(0.5,-0.5)*rect.zw;
    float determinant=uvDx.x*uvDy.y-uvDx.y*uvDy.x;
    float scale=max(dot(uvDx,uvDx),dot(uvDy,uvDy));
    // FP32 roundoff allowance validated in the near/far fixtures; the depth floor guards small normalized values.
    float roundoff=8.0*1.192092896e-7*max(abs(ndc.z),0.25);
    // Degenerate footprints retain finite depth and FP32 tolerance without a large constant bias.
    if(scale<=1e-30 || abs(determinant)<=scale*1e-6) return float2(ndc.z,roundoff);
    float2 gradient=float2(ndcDx.z*uvDy.y-uvDx.y*ndcDy.z,uvDx.x*ndcDy.z-ndcDx.z*uvDy.x)/determinant;
    float receiverDepth=ndc.z+dot(gradient,centerUv-atlasUv);
    // D3D11 snaps XY to eight fractional bits: each axis can move by half of 1/256 shadow pixel.
    float rasterError=dot(abs(gradient),texel)*(1.0/512.0);
    roundoff=8.0*1.192092896e-7*max(abs(receiverDepth),0.25);
    return float2(receiverDepth,rasterError+roundoff);
}
float EvaluateShadow(float4 atlasRect, float4 shadowMetadata, float4x4 worldToShadowClip, float3 worldPosition) {
    float3 worldDx=ddx(worldPosition),worldDy=ddy(worldPosition);
    if (shadowMetadata.x <= 0.5f || ShadowMetadata.x <= 0.5f) {
        return 1.0f;
    }

    if(shadowMetadata.z<1.5 && CascadeDepths.w>1.5 && dot(float4(worldPosition,1),CascadeDepthPlane)>CascadeDepths.y) {
        worldToShadowClip=CascadeWorldToShadowClip;atlasRect=CascadeAtlasRect;
    }
    float4 shadowClip = mul(float4(worldPosition, 1.0f), worldToShadowClip);
    if (abs(shadowClip.w) <= 0.0001f) {
        return 1.0f;
    }

    float3 shadowNdc = shadowClip.xyz / shadowClip.w;
    float2 shadowUv = float2((shadowNdc.x * 0.5f) + 0.5f, (-shadowNdc.y * 0.5f) + 0.5f);
    if (shadowUv.x < 0.0f || shadowUv.x > 1.0f || shadowUv.y < 0.0f || shadowUv.y > 1.0f || shadowNdc.z < 0.0f || shadowNdc.z > 1.0f) {
        return 1.0f;
    }

    float2 atlasUv = atlasRect.xy + (shadowUv * atlasRect.zw);
    float sampledDepth;
    float receiverDepth=shadowNdc.z;
    float shadowBias=0.01f;
    if(CascadeDepths.w>1.5) {
        uint width,height;ShadowAtlasTexture.GetDimensions(width,height);
        int2 lower=int2(atlasRect.xy*float2(width,height)),upper=int2((atlasRect.xy+atlasRect.zw)*float2(width,height))-1;
        int2 pixel=clamp(int2(atlasUv*float2(width,height)),lower,upper);
        sampledDepth=ShadowAtlasTexture.Load(int3(pixel,0)).r;
        float2 receiverPlane=HardShadowReceiverPlane(worldDx,worldDy,shadowClip,worldToShadowClip,atlasRect,atlasUv,(float2(pixel)+0.5)/float2(width,height),float2(1.0/width,1.0/height));
        receiverDepth=receiverPlane.x;shadowBias=receiverPlane.y;
    } else sampledDepth=ShadowAtlasTexture.Sample(ShadowAtlasSampler, atlasUv).r;
    float visibility = (receiverDepth - shadowBias) <= sampledDepth ? 1.0f : 0.0f;
    return lerp(1.0f, visibility, shadowMetadata.y);
}

float3 EvaluateForwardLight(
    float4 colorAndType,
    float4 directionAndShadow,
    float4 positionAndRange,
    float4 spotAngles,
    float4 shadowAtlasRect,
    float4 shadowSlotMetadata,
    float4x4 worldToShadowClip,
    float3 surfaceColor,
    float3 worldPosition,
    float3 worldNormal,
    float3 viewDirection) {
    int lightType = (int)(colorAndType.w + 0.5f);
    float3 radiance = colorAndType.xyz;
    float3 lightDirection = float3(0.0f, 0.0f, 0.0f);
    float attenuation = 1.0f;

    if (lightType == 0) {
        lightDirection = normalize(-directionAndShadow.xyz);
    } else {
        float3 toLight = positionAndRange.xyz - worldPosition;
        float distanceToLight = length(toLight);
        if (distanceToLight <= 0.0001f || positionAndRange.w <= 0.0f) {
            return float3(0.0f, 0.0f, 0.0f);
        }

        lightDirection = toLight / distanceToLight;
        float normalizedDistance = saturate(distanceToLight / positionAndRange.w);
        float rangeAttenuation = 1.0f - (normalizedDistance * normalizedDistance);
        attenuation = rangeAttenuation * rangeAttenuation;

        if (lightType == 2) {
            float3 lightForward = normalize(directionAndShadow.xyz);
            float3 lightToSurface = normalize(worldPosition - positionAndRange.xyz);
            float cone = dot(lightForward, lightToSurface);
            float coneRange = max(spotAngles.x - spotAngles.y, 0.0001f);
            float spotAttenuation = saturate((cone - spotAngles.y) / coneRange);
            attenuation *= spotAttenuation * spotAttenuation;
        }
    }

    if (attenuation <= 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }

    attenuation *= EvaluateShadow(shadowAtlasRect, shadowSlotMetadata, worldToShadowClip, worldPosition);
    float diffuse = saturate(dot(worldNormal, lightDirection));
    if (diffuse <= 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }

    float3 halfVector = normalize(lightDirection + viewDirection);
    float specular = pow(saturate(dot(worldNormal, halfVector)), 32.0f);
    float3 diffuseColor = surfaceColor * radiance * diffuse * attenuation;
    float3 specularColor = radiance * specular * 0.35f * attenuation;
    return diffuseColor + specularColor;
}

float4 PSMain(PSInput input) : SV_TARGET {
    float4 sampledBaseColor = baseColor;
    float3 surfaceColor = sampledBaseColor.rgb;
    float3 ambientColor = float3(0.12f, 0.13f, 0.15f);
    float3 normal = normalize(input.WorldNormal);
    float3 viewDirection = normalize(CameraPosition.xyz - input.WorldPosition);
    float3 color = surfaceColor * ambientColor;
    int activeLightCount = (int)(LightMetadata.x + 0.5f);

    if (activeLightCount > 0) {
        color += EvaluateForwardLight(Light0ColorAndType, Light0DirectionAndShadow, Light0PositionAndRange, Light0SpotAngles, ShadowLight0AtlasRect, ShadowLight0Metadata, ShadowLight0WorldToShadowClip, surfaceColor, input.WorldPosition, normal, viewDirection);
    }

    if (activeLightCount > 1) {
        color += EvaluateForwardLight(Light1ColorAndType, Light1DirectionAndShadow, Light1PositionAndRange, Light1SpotAngles, ShadowLight1AtlasRect, ShadowLight1Metadata, ShadowLight1WorldToShadowClip, surfaceColor, input.WorldPosition, normal, viewDirection);
    }

    if (activeLightCount > 2) {
        color += EvaluateForwardLight(Light2ColorAndType, Light2DirectionAndShadow, Light2PositionAndRange, Light2SpotAngles, ShadowLight2AtlasRect, ShadowLight2Metadata, ShadowLight2WorldToShadowClip, surfaceColor, input.WorldPosition, normal, viewDirection);
    }

    if (activeLightCount > 3) {
        color += EvaluateForwardLight(Light3ColorAndType, Light3DirectionAndShadow, Light3PositionAndRange, Light3SpotAngles, ShadowLight3AtlasRect, ShadowLight3Metadata, ShadowLight3WorldToShadowClip, surfaceColor, input.WorldPosition, normal, viewDirection);
    }

    return float4(NativeOutput.x>0.5 ? OutputSceneScRgb(color) : saturate(color), sampledBaseColor.a);
}
)";

        /// Vertex shader used by the directional shadow depth pass.


        /// Pixel shader used by the directional shadow depth pass.


        /// Vertex shader used by the fullscreen diagnostic pass.
        constexpr const char* DiagnosticVertexShaderSource = R"(
struct VSInput {
    float3 Position : POSITION;
};

struct VSOutput {
    float4 Position : SV_POSITION;
};

VSOutput VSMain(VSInput input) {
    VSOutput output;
    output.Position = float4(input.Position, 1.0f);
    return output;
}
)";

        /// Pixel shader used by the fullscreen diagnostic pass.
        constexpr const char* DiagnosticPixelShaderSource = R"(
float4 PSMain() : SV_TARGET {
    return float4(0.05f, 0.7f, 0.95f, 1.0f);
}
)";

        /// Packs one native 2D quad vertex in clip space.
        struct Win32QuadVertex {
            DirectX::XMFLOAT3 Position;
            DirectX::XMFLOAT2 UV;
            DirectX::XMFLOAT4 Color;
        };
        static_assert(sizeof(Win32QuadVertex) == 36);

        /// Stores the constants consumed by the native rounded-rect SDF shader path.
        struct alignas(16) Win32RoundedRectShaderConstants {
            DirectX::XMFLOAT4 DestRect;
            DirectX::XMFLOAT4 Params1;
            DirectX::XMFLOAT4 FillColor;
            DirectX::XMFLOAT4 BorderColor;
        };

        static_assert((sizeof(Win32RoundedRectShaderConstants) % 16) == 0, "Rounded-rect constant buffer size must stay 16-byte aligned.");

        /// Vertex shader used by the native 2D quad pass.
        constexpr const char* QuadVertexShaderSource = R"(
struct VSInput {
    float3 Position : POSITION;
    float2 UV : TEXCOORD0;
    float4 Color : COLOR0;
};

struct PSInput {
    float4 Position : SV_POSITION;
    float2 UV : TEXCOORD0;
    float4 Color : COLOR0;
};

PSInput VSMain(VSInput input) {
    PSInput output;
    output.Position = float4(input.Position, 1.0f);
    output.UV = input.UV;
    output.Color = input.Color;
    return output;
}
)";

        /// Pixel shader used by the native 2D quad pass.
        const std::string& QuadPixelShaderSource = NativeUiQuadShader;

        /// Vertex shader used by the native rounded-rect SDF pass.
        constexpr const char* RoundedRectVertexShaderSource = R"(
cbuffer RoundedRectBuffer : register(b0) {
    float4 DestRect;
    float4 Params1;
    float4 FillColor;
    float4 BorderColor;
};

struct VSInput {
    float3 Position : POSITION;
    float2 UV : TEXCOORD0;
    float4 Color : COLOR0;
};

struct PSInput {
    float4 Position : SV_POSITION;
    float2 LocalPosition : TEXCOORD0;
};

PSInput VSMain(VSInput input) {
    PSInput output;
    output.Position = float4(input.Position, 1.0f);
    output.LocalPosition = (input.UV - 0.5f) * DestRect.zw;
    return output;
}
)";

        /// Pixel shader used by the native rounded-rect SDF pass.
        const std::string& RoundedRectPixelShaderSource = NativeUiRoundedRectShader;

        /// Throws when one native DirectX operation fails.
        void ThrowIfFailed(HRESULT result, const char* message) {
            if (FAILED(result)) {
                throw std::runtime_error(message);
            }
        }

        /// Copies one HelEngine matrix into the native shader constant-buffer layout.
        DirectX::XMFLOAT4X4 StoreMatrix(const ::float4x4& value) {
            return DirectX::XMFLOAT4X4(
                value.M11.ToSingle(), value.M12.ToSingle(), value.M13.ToSingle(), value.M14.ToSingle(),
                value.M21.ToSingle(), value.M22.ToSingle(), value.M23.ToSingle(), value.M24.ToSingle(),
                value.M31.ToSingle(), value.M32.ToSingle(), value.M33.ToSingle(), value.M34.ToSingle(),
                value.M41.ToSingle(), value.M42.ToSingle(), value.M43.ToSingle(), value.M44.ToSingle());
        }

        /// Converts one packed HelEngine color into normalized DirectX shader color channels.
        DirectX::XMFLOAT4 ConvertColor(byte4 color) {
            return DirectX::XMFLOAT4(
                static_cast<float>(color.X) / 255.0f,
                static_cast<float>(color.Y) / 255.0f,
                static_cast<float>(color.Z) / 255.0f,
                static_cast<float>(color.W) / 255.0f);
        }

        /// Resolves one diagnostics log path beside the packaged executable.
        std::filesystem::path ResolveRenderDiagnosticsLogPath() {
            wchar_t buffer[MAX_PATH];
            DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
            if (length == 0) {
                return std::filesystem::path("helengine_windows.render.log");
            }

            return std::filesystem::path(buffer).parent_path() / "helengine_windows.render.log";
        }

        /// Resolves one first-frame render snapshot path beside the packaged executable.
        std::filesystem::path ResolveRenderSnapshotLogPath() {
            wchar_t buffer[MAX_PATH];
            DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
            if (length == 0) {
                return std::filesystem::path("win32-render-snapshot.log");
            }

            return std::filesystem::path(buffer).parent_path() / "win32-render-snapshot.log";
        }

        /// Appends one one-line message to the first-frame Windows render snapshot log.
        void AppendRenderSnapshotLine(const HeCppString& line) {
            std::ofstream stream(ResolveRenderSnapshotLogPath(), std::ios::app);
            if (!stream.is_open()) {
                return;
            }

            stream << line.raw() << '\n';
        }

        /// Appends one line to the packaged Windows render diagnostics log.
        void AppendRenderDiagnosticsLine(const HeCppString& line) {
            std::ofstream stream(ResolveRenderDiagnosticsLogPath(), std::ios::app);
            if (!stream.is_open()) {
                return;
            }

            stream << line.raw() << '\n';
        }

        /// Returns whether one scalar is within the supplied tolerance of the expected value.
        bool IsApproximately(Real value, RealEvaluation expectedValue, RealEvaluation tolerance) {
            return RealMath::Abs(value - expectedValue) <= tolerance;
        }

        /// Returns whether one entity transform matches the authored central directional-shadow plaza tower.
        bool IsDirectionalShadowCentralTower(Entity* entity) { 
            if (entity == nullptr) { 
                return false; 
            } 

            const float3 position = entity->get_Position();
            const float3 scale = entity->get_Scale();
            return IsApproximately(position.X, 0.0f, 0.5f)
                && IsApproximately(position.Y, 9.0f, 0.5f)
                && IsApproximately(position.Z, -12.0f, 0.5f)
                && IsApproximately(scale.X, 7.0f, 0.5f) 
                && IsApproximately(scale.Y, 18.0f, 0.5f) 
                && IsApproximately(scale.Z, 7.0f, 0.5f); 
        } 

        /// Returns whether one entity matches the authored ground cube used by the ground-cube probe diagnostic scene.
        bool IsGroundCubeProbeGround(Entity* entity) {
            if (entity == nullptr) {
                return false;
            }

            const float3 position = entity->get_Position();
            const float3 scale = entity->get_Scale();
            return IsApproximately(position.X, 0.0f, 0.1f)
                && IsApproximately(position.Y, -0.5f, 0.1f)
                && IsApproximately(position.Z, 0.0f, 0.1f)
                && IsApproximately(scale.X, 15.0f, 0.1f)
                && IsApproximately(scale.Y, 1.0f, 0.1f)
                && IsApproximately(scale.Z, 15.0f, 0.1f);
        }

        /// Returns whether one entity matches the authored elevated cube used by the ground-cube probe diagnostic scene.
        bool IsGroundCubeProbeCube(Entity* entity) {
            if (entity == nullptr) {
                return false;
            }

            const float3 position = entity->get_Position();
            const float3 scale = entity->get_Scale();
            return position.Y > 0.0f
                && IsApproximately(position.Z, 0.0f, 0.1f)
                && IsApproximately(scale.X, 1.0f, 0.1f)
                && IsApproximately(scale.Y, 1.0f, 0.1f)
                && IsApproximately(scale.Z, 1.0f, 0.1f);
        }

        /// Finds one tracked probe-cube slot for the supplied entity.
        int FindProbeCubeDebugSlot(Entity* entity) {
            if (entity == nullptr) {
                return -1;
            }

            for (int index = 0; index < MaxProbeCubeDebugSlotCount; index++) {
                if (ProbeCubeDebugSlots[static_cast<std::size_t>(index)].EntityValue == entity) {
                    return index;
                }
            }

            return -1;
        }

        /// Finds or reserves one tracked probe-cube slot for the supplied entity.
        int GetOrCreateProbeCubeDebugSlot(Entity* entity) {
            if (entity == nullptr) {
                return -1;
            }

            int existingIndex = FindProbeCubeDebugSlot(entity);
            if (existingIndex >= 0) {
                return existingIndex;
            }

            for (int index = 0; index < MaxProbeCubeDebugSlotCount; index++) {
                ProbeCubeDebugSlot& slot = ProbeCubeDebugSlots[static_cast<std::size_t>(index)];
                if (slot.EntityValue == nullptr) {
                    slot.EntityValue = entity;
                    slot.FrameCount = 0;
                    return index;
                }
            }

            return -1;
        }
 
        /// Builds one stable generated identifier for a runtime texture that was created from embedded raw data. 
        std::string BuildGeneratedTextureResourceId() { 
            GeneratedTextureResourceId++; 
            return "__generated_runtime_texture_" + std::to_string(GeneratedTextureResourceId);
        }

        /// Builds one richer diagnostics detail string for a runtime texture upload.
        std::string BuildTextureDiagnosticsDetail(TextureAsset* data, const std::string& textureId) {
            if (data == nullptr) {
                return "source=unknown";
            }

            std::ostringstream builder;
            builder << "width=" << data->Width
                << " height=" << data->Height
                << " runtime_asset_id=" << data->get_RuntimeAssetId();

#if __has_include("RuntimeSceneLoadService.hpp")
            if (Core::get_Instance() != nullptr && Core::get_Instance()->get_SceneLoadService() != nullptr) {
                RuntimeSceneLoadService* sceneLoadService = Core::get_Instance()->get_SceneLoadService();
                builder << " scene_load_stage=" << sceneLoadService->get_LastTraceStage().raw();
                builder << " root_entity_index=" << sceneLoadService->get_LastTraceRootEntityIndex();
                builder << " entity_depth=" << sceneLoadService->get_LastTraceEntityDepth();
                builder << " component_type=" << sceneLoadService->get_LastTraceComponentTypeId().raw();
            }
#endif

            if (!textureId.empty() && textureId.rfind("__generated_runtime_texture_", 0) != 0) {
                builder << " source=authored";
                return builder.str();
            }

            builder << " source=generated";
#if __has_include("FontAssetBinarySerializer.hpp")
            const std::string fontDeserializeStage = FontAssetBinarySerializer::get_LastDeserializeStage().raw();
            if (fontDeserializeStage == "BuildRuntimeTexture") {
                builder << " generated_kind=font_atlas";
                builder << " font_deserialize_stage=" << fontDeserializeStage;
#if __has_include("RuntimeSceneAssetReferenceResolver.hpp")
                if (Core::get_Instance() != nullptr && Core::get_Instance()->get_SceneAssetReferenceResolver() != nullptr) {
                    RuntimeSceneAssetReferenceResolver* referenceResolver = Core::get_Instance()->get_SceneAssetReferenceResolver();
                    builder << " text_font_relative_path=" << referenceResolver->get_LastTextFontRelativePath().raw();
                    builder << " text_font_load_stage=" << referenceResolver->get_LastTextLoadStage().raw();
                }
#endif
                return builder.str();
            }

            if (!fontDeserializeStage.empty()) {
                builder << " font_deserialize_stage=" << fontDeserializeStage;
            }
#endif
            if (data->IsEngineOwned) {
                builder << " generated_kind=engine_owned";
                return builder.str();
            }

            builder << " generated_kind=unlabeled";
            return builder.str();
        }

        /// Creates a descriptor for one default mesh vertex input layout.
        std::vector<D3D11_INPUT_ELEMENT_DESC> BuildDefaultInputElements() {
            std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
            elements.push_back({ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 });
            elements.push_back({ "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 });
            elements.push_back({ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 });
            return elements;
        }
    }

    /// <summary>Releases camera-owned temporal allocations after their complete backend type is available.</summary>
    Win32RenderManager3D::~Win32RenderManager3D() = default;

    /// Creates the native renderer bridge for one DirectX11 bootstrap.
    Win32RenderManager3D::Win32RenderManager3D(DirectX11Bootstrap& bootstrap, Win32RenderManager2D& renderManager2D)
        : Bootstrap(bootstrap)
        , OutputBootstrap(&bootstrap)
        , RenderManager2DBridge(&renderManager2D)
        , CurrentViewProjection(::float4x4::get_Identity())
        , CurrentShadowViewProjection(::float4x4::get_Identity())
        , CurrentCameraPosition(0.0f, 0.0f, 0.0f) {
        ShaderCompilation=std::make_unique<DirectX11ShaderCompilation>(std::vector<DirectX11ShaderRequest>{
            {VertexShaderSource,"EngineMesh","VSMain","vs_5_0",0,{}},
            {PixelShaderSource,"EngineMesh","PSMain","ps_5_0",0,{}},
            {DiagnosticVertexShaderSource,"EngineDiagnostic","VSMain","vs_5_0",0,{}},
            {DiagnosticPixelShaderSource,"EngineDiagnostic","PSMain","ps_5_0",0,{}},
            {ShadowVertexShaderSource,"EngineShadow","VSMain","vs_5_0",0,{}},
            {ShadowPixelShaderSource,"EngineShadow","PSMain","ps_5_0",0,{}}
        });
    }

    /// Applies the back-buffer alpha mode and the overlay background once at startup, before the first Draw.
    /// Straight keeps today's clears and the inherited 3D blend state byte for byte; Premultiplied premultiplies the
    /// clears (or clears to fully transparent for the transparent background) and binds the 2D bridge's
    /// premultiplied-destination src-over blend state at the start of each camera's 3D pass.
    void Win32RenderManager3D::ConfigureAlphaMode(Win32RenderAlphaMode alphaMode, Win32OverlayBackground overlayBackground) {
        if (IsAlphaModeConfigured) {
            throw std::logic_error("The Windows 3D render bridge alpha mode is applied once at startup and cannot be changed.");
        }

        AlphaMode = alphaMode;
        OverlayBackground = overlayBackground;
        IsAlphaModeConfigured = true;
    }

#ifdef HELENGINE_VOXEL_GI
    /// <summary>Reuses equal transport settings and replaces changed volumes only after complete resource initialization.</summary>
    void Win32RenderManager3D::ConfigureSceneGi(Core* owner, DirectionalLightComponent* sun, const helgi::Config& config, std::uint32_t workItems) {
        ClearSceneInk();
        ClearSceneSsgi();
        if(SceneGi && SceneGi->Matches(config)) {SceneGi->Reconfigure(owner,sun,workItems);return;}
        auto replacement=std::make_unique<Win32SceneGi>(Bootstrap.GetDevice(),owner,sun,config,workItems);
        ClearSceneGi();
        SceneGi=std::move(replacement);
    }

    namespace {
        /// <summary>Requires explicit zero/one launch flags and preserves malformed environment values as visible errors.</summary>
        bool ReadSceneGiDebugFlag(const wchar_t* name,const char* displayName) {
            wchar_t value[2]{};SetLastError(ERROR_SUCCESS);
            const DWORD length=GetEnvironmentVariableW(name,value,2);const DWORD error=GetLastError();
            if(length==0 && error==ERROR_ENVVAR_NOT_FOUND) return false;
            if(length==1 && (value[0]==L'0' || value[0]==L'1')) return value[0]==L'1';
            throw std::invalid_argument(std::string(displayName)+" must be unset, 0 or 1.");
        }
    }

    /// <summary>Activates explicit renderer-only diagnostics while retaining the original live camera identities.</summary>
    void Win32RenderManager3D::ConfigureSceneGiDebugCameras(ICamera* mainCamera,ICamera* glassCamera) {
        const bool spheres=ReadSceneGiDebugFlag(L"HELENGINE_GI_DEBUG_SPHERES","HELENGINE_GI_DEBUG_SPHERES");
        const bool indirectOnly=ReadSceneGiDebugFlag(L"HELENGINE_GI_INDIRECT_ONLY","HELENGINE_GI_INDIRECT_ONLY");
        if(spheres && indirectOnly) throw std::invalid_argument("Voxel sphere and indirect-only diagnostics cannot run concurrently.");
        if(!SceneGi) throw std::logic_error("ConfigureSceneGi must precede diagnostic camera registration.");
        const bool enabled=spheres || indirectOnly;
        if(enabled && (!mainCamera || !glassCamera || mainCamera==glassCamera || !mainCamera->get_Parent() || !glassCamera->get_Parent())) throw std::invalid_argument("Voxel diagnostics require the original distinct live cameras.");
        const bool changed=SceneGi->IsDebugSpheresEnabled()!=spheres || SceneGi->IsIndirectOnly()!=indirectOnly || GiDebugMainCamera!=(enabled?mainCamera:nullptr) || GiDebugGlassCamera!=(enabled?glassCamera:nullptr);
        SceneGi->ConfigureDebugSpheres(spheres);SceneGi->ConfigureIndirectOnly(Bootstrap.GetDeviceContext(),indirectOnly);
        GiDebugMainCamera=enabled?mainCamera:nullptr;GiDebugGlassCamera=enabled?glassCamera:nullptr;
        if(changed) LastGiUsageUpdateSeconds=-1;
        if(changed || !enabled) {
            RuntimeRenderDiagnostics::WriteHostEvent("scene-gi-debug-spheres",spheres?"mode=1 state=awaiting_published_field filter=receiver_weight cameras=2 main=probes glass=2d_only":"mode=0 ordinary_rendering=1");
            RuntimeRenderDiagnostics::WriteHostEvent("scene-gi-indirect-only",indirectOnly?"mode=1 output=rgb_irradiance_over_pi receiver=neutral source_albedo=preserved post=off direct=off":"mode=0");
        }
    }

    /// <summary>Captures exact original-camera visibility and accepted sampler taps once per unchanged scene update.</summary>
    void Win32RenderManager3D::UpdateSceneGiUsage() {
        if(!SceneGi || !SceneGi->IsDebugSpheresEnabled()) return;
        ICamera* cameras[]={GiDebugMainCamera,GiDebugGlassCamera};
        if(!cameras[0] || !cameras[1]) throw std::logic_error("Sphere receiver tracking requires both original camera registrations.");
        std::array<float,44> cameraState{};std::array<std::uint64_t,2> layers{};D3D11_VIEWPORT viewports[2]{};::float4x4 projections[2];bool enabled[2]{};
        for(unsigned index=0;index<2;++index) {
            auto* camera=cameras[index];enabled[index]=camera->get_Parent() && camera->get_Parent()->get_IsHierarchyEnabled() && camera->get_RenderTarget()==nullptr;
            viewports[index]=ResolveSceneSsgiViewport(camera);
            projections[index]=BuildSceneViewProjection(camera,viewports[index]);const auto stored=StoreMatrix(projections[index]);
            std::memcpy(cameraState.data()+index*22,&stored,16*sizeof(float));cameraState[index*22+16]=viewports[index].TopLeftX;cameraState[index*22+17]=viewports[index].TopLeftY;cameraState[index*22+18]=viewports[index].Width;cameraState[index*22+19]=viewports[index].Height;cameraState[index*22+20]=enabled[index]?1.f:0.f;cameraState[index*22+21]=static_cast<float>(OutputBootstrap->GetSampleCount());layers[index]=static_cast<std::uint64_t>(camera->get_LayerMask());
        }
        const double update=SceneGi->GetSceneUpdateSeconds();const auto generation=SceneGi->GetPublishedGeneration();
        if(update==LastGiUsageUpdateSeconds && generation==LastGiUsageGeneration && cameraState==LastGiUsageCameraState && layers==LastGiUsageLayers) return;
        auto* usage=SceneGi->GetDebugUsage();const auto previousProjection=CurrentViewProjection;const auto previousPosition=CurrentCameraPosition;
        SceneGi->BeginDebugUsage(Bootstrap.GetDeviceContext());
        try {
            if(generation>0) for(unsigned index=0;index<2;++index) {
                if(!enabled[index]) continue;
                auto* queue=cameras[index]->get_RenderQueue3D();if(!queue) continue;
                CurrentViewProjection=projections[index];CurrentCameraPosition=cameras[index]->get_Parent()->get_Position();
                usage->BeginCamera(viewports[index].Width,viewports[index].Height,OutputBootstrap->GetSampleCount());
                ActiveGiUsage=usage;queue->VisitOrdered(this);usage->BeginReaders();queue->VisitOrdered(this);ActiveGiUsage=nullptr;
            }
        } catch(...) {ActiveGiUsage=nullptr;CurrentViewProjection=previousProjection;CurrentCameraPosition=previousPosition;usage->End();throw;}
        CurrentViewProjection=previousProjection;CurrentCameraPosition=previousPosition;usage->End();
        if(LastGiUsageUpdateSeconds<0 || LastGiUsageGeneration!=generation) RuntimeRenderDiagnostics::WriteHostEvent("scene-gi-debug-spheres","mode=1 filter=receiver_weight cameras=2 stage="+std::string(generation>0?"capture_ready":"awaiting_field")+" generation="+std::to_string(generation)+" samples="+std::to_string(OutputBootstrap->GetSampleCount()));
        LastGiUsageUpdateSeconds=update;LastGiUsageGeneration=generation;LastGiUsageCameraState=cameraState;LastGiUsageLayers=layers;
    }

    /// <summary>Clears scene-specific device bindings before releasing the borrowed transport sources.</summary>
    void Win32RenderManager3D::ClearSceneGi() {
        auto* context=Bootstrap.GetDeviceContext();
        if(context!=nullptr) {
            ID3D11Buffer* buffer=nullptr;ID3D11ShaderResourceView* view=nullptr;
            context->PSSetConstantBuffers(9,1,&buffer);context->PSSetShaderResources(17,1,&view);
        }
        GiDebugMainCamera=nullptr;GiDebugGlassCamera=nullptr;ActiveGiUsage=nullptr;LastGiUsageUpdateSeconds=-1;LastGiUsageGeneration=0;SceneGi.reset();
    }
#endif

    /// <summary>Registers explicit scene identities and replaces prior transport only after validating both camera registrations.</summary>
    void Win32RenderManager3D::ConfigureSceneSsgi(Core* owner, DirectionalLightComponent* sun, ICamera* firstCamera, ICamera* secondCamera, bool indirectOnly) {
        ClearSceneInk();
        if(!owner || !owner->get_ObjectManager() || !sun || !sun->get_Parent() || !firstCamera || !secondCamera || firstCamera==secondCamera || !firstCamera->get_Parent() || !secondCamera->get_Parent())
            throw std::invalid_argument("Shared SSGI requires an initialized scene, authored sun and two distinct live cameras.");
        if(CameraToonPasses.find(firstCamera)==CameraToonPasses.end() || CameraToonPasses.find(secondCamera)==CameraToonPasses.end())
            throw std::logic_error("Both shared SSGI receivers require existing camera toon/effects registrations.");
        auto replacement=std::make_unique<Win32SceneSsgi>(Bootstrap.GetDevice());
        ClearSceneSsgi();
#ifdef HELENGINE_VOXEL_GI
        ClearSceneGi();
#endif
        SceneSsgi=std::move(replacement);SsgiOwner=owner;SsgiSun=sun;SsgiFirstCamera=firstCamera;SsgiSecondCamera=secondCamera;SsgiIndirectOnly=indirectOnly;
        RuntimeRenderDiagnostics::WriteHostEvent("scene-ssgi-configure",std::string("shared_cameras=2 voxel=off indirect_only=")+(indirectOnly?"1":"0")+" capture_cap=960x540 rays=8 steps=24");
    }
    /// <summary>Clears reserved device bindings and borrowed scene identities during explicit teardown.</summary>
    void Win32RenderManager3D::ClearSceneSsgi() {
        if(Bootstrap.GetDeviceContext()) Win32SceneSsgi::ClearBindings(Bootstrap.GetDeviceContext());
        SceneSsgi.reset();SsgiOwner=nullptr;SsgiSun=nullptr;SsgiFirstCamera=nullptr;SsgiSecondCamera=nullptr;SsgiCaptureActive=false;SsgiReceiverActive=false;SsgiIndirectOnly=false;LastSsgiUpdateSeconds=-1;SsgiSourceWidth=SsgiSourceHeight=0;
    }
    /// <summary>Uses the camera's actual layout output rather than whichever output is currently being presented.</summary>
    D3D11_VIEWPORT Win32RenderManager3D::ResolveSceneSsgiViewport(ICamera* camera) {
        const auto size=GetCameraLayoutSize(camera);const auto authored=camera->get_Viewport();
        D3D11_VIEWPORT viewport{authored.X.ToSingle(),authored.Y.ToSingle(),authored.Z.ToSingle(),authored.W.ToSingle(),0,1};
        if(viewport.Width>0 && viewport.Width<=1 && viewport.Height>0 && viewport.Height<=1) {
            viewport.TopLeftX*=size.X;viewport.TopLeftY*=size.Y;viewport.Width*=size.X;viewport.Height*=size.Y;
        }
        if(viewport.Width<=0 || viewport.Height<=0) {viewport.TopLeftX=viewport.TopLeftY=0;viewport.Width=static_cast<float>(size.X);viewport.Height=static_cast<float>(size.Y);}
        return viewport;
    }
    /// <summary>Uses the same right-handed perspective construction as ordinary output rendering.</summary>
    ::float4x4 Win32RenderManager3D::BuildSceneViewProjection(ICamera* camera,const D3D11_VIEWPORT& viewport) {
        float3 position=camera->get_Parent()->get_Position();const float4 orientation=camera->get_Parent()->get_Orientation();
        float3 target=position+float4::RotateVector(float3(0,0,-1),orientation);float3 up=float4::RotateVector(float3(0,1,0),orientation);
        ::float4x4 view,projection,result;float4x4::CreateLookAt__ref0_ref1_ref2_out3(position,target,up,view);
        RealEvaluation nearPlane=camera->get_NearPlaneDistance(),farPlane=camera->get_FarPlaneDistance();
        if(nearPlane<=0 || farPlane<=nearPlane) throw std::invalid_argument("Scene rendering requires valid authored camera clipping planes.");
        float4x4::CreatePerspectiveFieldOfView__out4(camera->get_FieldOfView(),viewport.Width/viewport.Height,nearPlane,farPlane,projection);
        float4x4::Multiply__ref0_ref1_out2(view,projection,result);return result;
    }
    /// <summary>Traverses authoritative scene drawables with union layer eligibility, independent of per-window render queues.</summary>
    bool Win32RenderManager3D::UpdateSceneSsgi() {
        if(!SceneSsgi) return true;
        if(!SsgiSun->get_Parent() || !SsgiFirstCamera->get_Parent() || !SsgiSecondCamera->get_Parent()) throw std::logic_error("ClearSceneSsgi must precede destruction of its registered scene sources.");
        if(!SceneSsgi->TryPrepare()) return false;
        const D3D11_VIEWPORT viewport=ResolveSceneSsgiViewport(SsgiFirstCamera),otherViewport=ResolveSceneSsgiViewport(SsgiSecondCamera);
        if(viewport.Width<=0 || viewport.Height<=0 || viewport.Width!=otherViewport.Width || viewport.Height!=otherViewport.Height) {
            // Window resize messages can arrive separately. Await synchronized layouts without displaying a stale field.
            LastSsgiUpdateSeconds=-1;return false;
        }
        ::float4x4 projection=BuildSceneViewProjection(SsgiFirstCamera,viewport),otherProjection=BuildSceneViewProjection(SsgiSecondCamera,otherViewport);
        const auto first=StoreMatrix(projection),second=StoreMatrix(otherProjection);
        const float* firstValues=&first._11;const float* secondValues=&second._11;
        for(unsigned index=0;index<16;++index) if(std::abs(firstValues[index]-secondValues[index])>0.00001f)
            throw std::logic_error("Shared SSGI cameras must retain the same pose and projection.");
        const UINT width=static_cast<UINT>(std::ceil(viewport.Width)),height=static_cast<UINT>(std::ceil(viewport.Height));
        const double updateSeconds=SsgiOwner->get_TotalElapsedSeconds();
        if(LastSsgiUpdateSeconds==updateSeconds && width==SsgiSourceWidth && height==SsgiSourceHeight) return true;
        ::float4x4 transposed;float4x4::Transpose__ref0_out1(projection,transposed);const auto matrix=StoreMatrix(transposed);
        std::array<float,36> parameters{};std::memcpy(parameters.data(),&matrix,16*sizeof(float));parameters[19]=SsgiIndirectOnly?1.0f:0.0f;
        const auto position=SsgiFirstCamera->get_Parent()->get_Position();const auto forward=float4::RotateVector(float3(0,0,-1),SsgiFirstCamera->get_Parent()->get_Orientation());
        parameters[20]=position.X.ToSingle();parameters[21]=position.Y.ToSingle();parameters[22]=position.Z.ToSingle();parameters[24]=forward.X.ToSingle();parameters[25]=forward.Y.ToSingle();parameters[26]=forward.Z.ToSingle();
        const auto sunDirection=LightDirectionUtility::GetEntityForwardDirection(SsgiSun->get_Parent());const auto sunColor=SsgiSun->get_Color();
        const float intensity=SsgiSun->get_Parent()->get_IsHierarchyEnabled()?SsgiSun->get_Intensity():0;
        parameters[28]=sunDirection.X.ToSingle();parameters[29]=sunDirection.Y.ToSingle();parameters[30]=sunDirection.Z.ToSingle();parameters[32]=sunColor.X.ToSingle()*intensity;parameters[33]=sunColor.Y.ToSingle()*intensity;parameters[34]=sunColor.Z.ToSingle()*intensity;
        auto* context=Bootstrap.GetDeviceContext();SceneSsgi->BeginCapture(context,width,height,parameters);CurrentViewProjection=projection;CurrentCameraPosition=position;
        ID3D11Buffer* transform=TransformBuffer.Get();context->VSSetConstantBuffers(0,1,&transform);context->PSSetConstantBuffers(0,1,&transform);
        auto* drawables=SsgiOwner->get_ObjectManager()->get_Drawables3D();const auto layers=SsgiFirstCamera->get_LayerMask()|SsgiSecondCamera->get_LayerMask();unsigned contributors=0;
        SsgiCaptureActive=true;
        try {
            for(int index=0;index<drawables->Count();++index) {
                auto* drawable=(*drawables)[index];if(!drawable || !drawable->get_Parent() || !drawable->get_Parent()->get_IsHierarchyEnabled() || (drawable->get_Parent()->get_LayerMask()&layers)==0) continue;
                Visit(drawable);++contributors;
            }
        } catch(...) {SsgiCaptureActive=false;Win32SceneSsgi::ClearBindings(context);throw;}
        SsgiCaptureActive=false;SceneSsgi->EndCapture(context);
        if(LastSsgiUpdateSeconds<0 || width!=SsgiSourceWidth || height!=SsgiSourceHeight)
            RuntimeRenderDiagnostics::WriteHostEvent("scene-ssgi-capture","shared_cameras=2 contributors="+std::to_string(contributors)+" source="+std::to_string(width)+"x"+std::to_string(height)+" source_feedback=0");
        LastSsgiUpdateSeconds=updateSeconds;SsgiSourceWidth=width;SsgiSourceHeight=height;return true;
    }

    /// <summary>Prepares complete live resources before replacing explicitly selected legacy transport.</summary>
    void Win32RenderManager3D::ConfigureSceneInk(Core* owner,DirectionalLightComponent* sun,DirectionalLightComponent* moon,ICamera* firstCamera,ICamera* secondCamera,const Win32SceneInkConfiguration& configuration) {
        if(!owner || !sun || !moon || sun==moon || !firstCamera || !secondCamera || firstCamera==secondCamera || !sun->get_Parent() || !moon->get_Parent() || !firstCamera->get_Parent() || !secondCamera->get_Parent()) throw std::invalid_argument("Realtime ink requires a live scene, distinct sun/moon sources and two distinct live cameras.");
        if(SceneInk) throw std::logic_error("ClearSceneInk must precede realtime scene reconfiguration.");
        if(CameraToonPasses.find(firstCamera)==CameraToonPasses.end() || CameraToonPasses.find(secondCamera)==CameraToonPasses.end()) throw std::logic_error("Realtime ink requires prior toon registration for both scene cameras.");
        auto replacement=std::make_unique<Win32SceneInk>(Bootstrap.GetDevice(),configuration);
        ClearSceneSsgi();
#ifdef HELENGINE_LIGHTMAP
        ClearSceneLightmap();
#endif
#ifdef HELENGINE_VOXEL_GI
        ClearSceneGi();
#endif
        SceneInk=std::move(replacement);InkOwner=owner;InkSun=sun;InkMoon=moon;InkFirstCamera=firstCamera;InkSecondCamera=secondCamera;
        LastInkShadowSeconds=LastInkBudgetSeconds=-1;LastInkShadowLight=nullptr;InkShadowDraws=0;InkShadowCascades={};InkShadowCasters.clear();InkShadowGeometry.clear();
        RuntimeRenderDiagnostics::WriteHostEvent("scene-ink-configure","profile=realtime face_edge=128 face_interval="+std::to_string(configuration.FaceIntervalSeconds)+" shadow_edge=1024 max_shadow_lights=1 raster_only=1 indirect_trace=0");
    }

    /// <summary>Requires explicit configuration before changing any live palette or reflection volume inputs.</summary>
    void Win32RenderManager3D::UpdateSceneInk(const Win32SceneInkConfiguration& configuration) {
        if(!SceneInk) throw std::logic_error("ConfigureSceneInk must precede palette updates.");SceneInk->Update(configuration);
    }

    /// <summary>Releases live bindings and borrowed source identities without reconstructing a legacy profile.</summary>
    void Win32RenderManager3D::ClearSceneInk() {
        if(InkCaptureActive) throw std::logic_error("Cannot remove realtime ink during its active capture.");
        if(SceneInk) Win32SceneInk::Unbind(Bootstrap.GetDeviceContext());SceneInk.reset();InkOwner=nullptr;InkSun=InkMoon=nullptr;InkFirstCamera=InkSecondCamera=nullptr;LastInkShadowSeconds=LastInkBudgetSeconds=-1;LastInkShadowLight=nullptr;InkShadowDraws=0;InkShadowCascades={};InkShadowCasters.clear();InkShadowGeometry.clear();
    }

    /// <summary>Uses the actual live sun/moon and their existing enabled flags for all room output and reflection draws.</summary>
    std::vector<LightComponent*> Win32RenderManager3D::SnapshotInkLights() const {
        std::vector<LightComponent*> result;
        // Reserve three local-light slots and use the dominant celestial source in the fourth.
        auto* celestial=InkSun->get_Intensity()>=InkMoon->get_Intensity()?InkSun:InkMoon;
        if(celestial->get_Parent()->get_IsHierarchyEnabled()) result.push_back(celestial);
        auto* points=InkOwner->get_ObjectManager()->get_PointLights();
        for(int index=0;index<points->Count();++index) {
            auto* point=(*points)[index];
            if(point && point->get_Parent() && point->get_Parent()->get_IsHierarchyEnabled() && point->get_Intensity()>0
                && (point->get_Parent()->get_LayerMask()&(InkFirstCamera->get_LayerMask()|InkSecondCamera->get_LayerMask()))!=0 && result.size()<4) result.push_back(point);
        }
        auto* spots=InkOwner->get_ObjectManager()->get_SpotLights();
        for(int index=0;index<spots->Count();++index) {
            auto* spot=(*spots)[index];
            if(spot && spot->get_Parent() && spot->get_Parent()->get_IsHierarchyEnabled() && spot->get_Intensity()>0
                && (spot->get_Parent()->get_LayerMask()&(InkFirstCamera->get_LayerMask()|InkSecondCamera->get_LayerMask()))!=0) result.push_back(spot);
        }
        return result;
    }

    /// <summary>Rasterizes the authoritative 3D drawable union once per due face with no 2D or receiver feedback.</summary>
    bool Win32RenderManager3D::UpdateSceneInkCapture() {
        if(!SceneInk) return true;
        if(!InkFirstCamera->get_Parent() || !InkSecondCamera->get_Parent()) throw std::logic_error("ClearSceneInk must precede destruction of its registered cameras.");
        auto* first=CameraToonPasses.at(InkFirstCamera).get();auto* second=CameraToonPasses.at(InkSecondCamera).get();
        if(!first->TryPrepare() || !second->TryPrepare()) return false;
        const double seconds=InkOwner->get_TotalElapsedSeconds();
        if(!SceneInk->IsFaceDue(seconds)) return true;
        auto* context=Bootstrap.GetDeviceContext();Win32SceneInkGpuState previousGpu(context);
        const auto previousProjection=CurrentViewProjection;const auto previousPosition=CurrentCameraPosition;auto* previousToon=ActiveToonPass;
        try {
            const auto lights=SnapshotInkLights();PrepareForwardLightState(lights);PrepareShadowState(InkFirstCamera,lights);
            const auto& configuration=SceneInk->GetCaptureConfiguration();const unsigned face=SceneInk->GetNextFace();
            const float directions[6][3]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
            const float ups[6][3]={{0,1,0},{0,1,0},{0,0,-1},{0,0,1},{0,1,0},{0,1,0}};
            float3 position(configuration.Position[0],configuration.Position[1],configuration.Position[2]);float3 target=position+float3(directions[face][0],directions[face][1],directions[face][2]);float3 up(ups[face][0],ups[face][1],ups[face][2]);
            ::float4x4 view,projection;float4x4::CreateLookAt__ref0_ref1_ref2_out3(position,target,up,view);
            if(InkFirstCamera->get_FarPlaneDistance()<=0.02f) throw std::logic_error("Ink capture requires a valid room camera far plane.");
            float4x4::CreatePerspectiveFieldOfView__out4(std::numbers::pi/2,1,0.02f,InkFirstCamera->get_FarPlaneDistance(),projection);
            // Direct3D cube coordinates require a left-handed face basis. Mirror the ordinary right-handed horizontal projection and preserve authored culling below.
            projection.M11=-projection.M11;
            float4x4::Multiply__ref0_ref1_out2(view,projection,CurrentViewProjection);CurrentCameraPosition=position;
            SceneInk->BeginFace(context);InkCaptureActive=true;
            auto* transform=TransformBuffer.Get();context->VSSetConstantBuffers(0,1,&transform);context->PSSetConstantBuffers(0,1,&transform);
            auto* drawables=InkOwner->get_ObjectManager()->get_Drawables3D();const auto layers=InkFirstCamera->get_LayerMask()|InkSecondCamera->get_LayerMask();std::unordered_set<IDrawable3D*> visited;
            for(auto* camera:{InkFirstCamera,InkSecondCamera}) {
                ActiveToonPass=camera==InkFirstCamera?first:second;
                for(int index=0;index<drawables->Count();++index) {
                    auto* drawable=(*drawables)[index];if(!drawable || !drawable->get_Parent() || !drawable->get_Parent()->get_IsHierarchyEnabled() || (drawable->get_Parent()->get_LayerMask()&camera->get_LayerMask()&layers)==0 || !visited.insert(drawable).second) continue;
                    Visit(drawable);
                }
            }
            InkCaptureActive=false;SceneInk->EndFace(context,seconds);
        } catch(...) {InkCaptureActive=false;SceneInk->CancelFace();ActiveToonPass=previousToon;CurrentViewProjection=previousProjection;CurrentCameraPosition=previousPosition;throw;}
        ActiveToonPass=previousToon;CurrentViewProjection=previousProjection;CurrentCameraPosition=previousPosition;
        if(LastInkBudgetSeconds<0 || seconds-LastInkBudgetSeconds>=1) {
            RuntimeRenderDiagnostics::WriteHostEvent("scene-ink-budget","captured_faces="+std::to_string(SceneInk->GetCapturedFaces())+" published_cycles="+std::to_string(SceneInk->GetPublishedCycles())+" shadow_passes="+std::to_string(InkShadowDraws)+" face_edge=128 shadow_edge=1024 shadow_cascades=2 shadow_atlas=2048x1792 spot_shadow_edge=512 point_face_edge=256 local_shadow_lights=3 max_faces_per_update=1 max_shadow_lights=4 gpu_timing=unmeasured");LastInkBudgetSeconds=seconds;
        }
        return true;
    }

    /// Returns the number of uploaded texture resources currently cached by the Windows bridge.
    std::size_t Win32RenderManager3D::GetTextureResourceCount() const {
        return TextureResources.size();
    }

    /// Returns the number of compiled material shader resources currently cached by the Windows bridge.
    std::size_t Win32RenderManager3D::GetMaterialShaderResourceCount() const {
        return MaterialShaderResources.size();
    }

    /// Returns the number of authored material constant buffers currently cached by the Windows bridge.
    std::size_t Win32RenderManager3D::GetMaterialConstantBufferCount() const {
        return MaterialConstantBuffers.GetCount();
    }

    /// Returns the number of uploaded runtime models currently retaining native vertex or index buffers.
    std::size_t Win32RenderManager3D::GetModelBufferCount() const {
        return LiveModelBufferCount;
    }

    /// Returns the total native bytes currently retained by uploaded model vertex buffers.
    std::size_t Win32RenderManager3D::GetModelVertexBufferBytes() const {
        return LiveModelVertexBufferBytes;
    }

    /// Returns the total native bytes currently retained by uploaded model index buffers.
    std::size_t Win32RenderManager3D::GetModelIndexBufferBytes() const {
        return LiveModelIndexBufferBytes;
    }

    /// Returns the total native bytes currently retained by authored material constant buffers.
    std::size_t Win32RenderManager3D::GetMaterialConstantBufferBytes() const {
        return LiveMaterialConstantBufferBytes;
    }

#ifdef HELENGINE_LIGHTMAP
    void Win32RenderManager3D::ConfigureSceneLightmap(Core* owner,DirectionalLightComponent* sun,ICamera* mainCamera,ICamera* glassCamera,const std::string& path,bool exportMode,const hellm::ProbeSettings& probe) {
        if(SceneLightmap) throw std::logic_error("ClearSceneLightmap must precede reconfiguration.");
        ClearSceneInk();
        ClearSceneSsgi();
#ifdef HELENGINE_VOXEL_GI
        ClearSceneGi();
#endif
        SceneLightmap=std::make_unique<Win32SceneLightmap>(owner,sun,mainCamera,glassCamera,*RenderManager2DBridge,*this,path,exportMode,probe);
    }
    float Win32RenderManager3D::GetSceneLightmapMetallic(ICamera* mainCamera,ICamera* glassCamera,RuntimeMaterial* material) const {
        const auto main=CameraToonPasses.find(mainCamera),glass=CameraToonPasses.find(glassCamera);
        if(main==CameraToonPasses.end() || glass==CameraToonPasses.end()) throw std::logic_error("Static material capture requires both registered scene cameras.");
        const float value=main->second->GetMaterialMetallic(material);
        if(value!=glass->second->GetMaterialMetallic(material)) throw std::logic_error("Static metallic transport must agree between scene cameras.");
        return value;
    }
    void Win32RenderManager3D::ClearSceneLightmap() {
        Win32SceneLightmap::Unbind(Bootstrap.GetDeviceContext());SceneLightmap.reset();
    }
    hellm::Texture Win32RenderManager2D::GetLightmapTexture(RuntimeTexture* texture) const {
        if(!texture) return {};
        const auto found=RuntimeTextureResourceOwners.find(texture);
        if(found==RuntimeTextureResourceOwners.end() || !found->second) throw std::logic_error("Lightmap diffuse texture has no retained upload resource.");
        const auto& resource=*found->second;
        if(resource.LightmapRgba.size()!=static_cast<std::size_t>(resource.Width)*resource.Height*4) throw std::logic_error("Lightmap diffuse texture has no retained RGBA8 pixels.");
        hellm::Texture result;result.Width=resource.Width;result.Height=resource.Height;result.Pixels.reserve(resource.LightmapRgba.size()/4);
        for(std::size_t index=0;index<resource.LightmapRgba.size();index+=4) {
            if(resource.LightmapRgba[index+3]!=255) throw std::invalid_argument("Static lightmap transport does not support alpha-cutout diffuse textures.");
            result.Pixels.push_back({resource.LightmapRgba[index]/255.0f,resource.LightmapRgba[index+1]/255.0f,resource.LightmapRgba[index+2]/255.0f});
        }
        return result;
    }
#endif

    /// Builds a GPU-ready runtime model from raw mesh asset metadata.
    bool Win32RuntimeModel::TryUpdateSkinnedVertices(ModelAsset* pose) {
        if (!UploadContext || !VertexBuffer || !StaticGeometry || !pose || !pose->Positions || !pose->Normals ||
            pose->Positions->Length != static_cast<int32_t>(VertexCount) ||
            pose->Normals->Length != static_cast<int32_t>(VertexCount) ||
            StaticGeometry->Vertices.size() != VertexCount) {
            return false;
        }
        static_assert(sizeof(DirectX11StaticMeshSource::Vertex) == sizeof(Win32VertexPositionNormalUV));
        auto& vertices = StaticGeometry->Vertices;
        for (UINT i = 0; i < VertexCount; ++i) {
            const float3& p = pose->Positions->Data[i];
            const float3& n = pose->Normals->Data[i];
            vertices[i].Position = DirectX::XMFLOAT3(p.X.ToSingle(), p.Y.ToSingle(), p.Z.ToSingle());
            vertices[i].Normal = DirectX::XMFLOAT3(n.X.ToSingle(), n.Y.ToSingle(), n.Z.ToSingle());
        }
        UploadContext->UpdateSubresource(VertexBuffer.Get(), 0, nullptr, vertices.data(), 0, 0);
        SetBounds(pose->BoundsMin, pose->BoundsMax);
        return true;
    }

    RuntimeModel* Win32RenderManager3D::BuildModelFromRaw(ModelAsset* data) {
        HELENGINE_TRACY_ZONE_N("Resource.BuildModel");
        Win32RuntimeModel* runtimeModel = new Win32RuntimeModel();
        if (data != nullptr) {
#ifdef HELENGINE_VOXEL_GI
            runtimeModel->GiMesh=Win32SceneGi::CaptureMesh(data);
#endif
#ifdef HELENGINE_LIGHTMAP
            runtimeModel->LightmapMesh=Win32SceneLightmap::CaptureMesh(data);
#endif
            HeCppString modelId = data->get_Id();
            runtimeModel->set_Id(modelId);
#if __has_include("ModelSubmeshResolver.hpp")
            // Preserve authored draw ranges so each material slot renders its own geometry.
            auto* submeshes = ModelSubmeshResolver::BuildRuntimeSubmeshes(data);
            runtimeModel->SetSubmeshes(submeshes);
            delete submeshes;
#endif

            runtimeModel->StaticGeometry=std::make_shared<DirectX11StaticMeshSource>();
            const int32_t positionCount = data->Positions != nullptr ? data->Positions->Length : 0;
            const int32_t normalCount = data->Normals != nullptr ? data->Normals->Length : 0;
            const int32_t texCoordCount = data->TexCoords != nullptr ? data->TexCoords->Length : 0;
            const int32_t vertexCount = std::min(positionCount, std::min(normalCount, texCoordCount));
            runtimeModel->SourceVertexBytes =
                static_cast<std::size_t>(positionCount) * sizeof(float3)
                + static_cast<std::size_t>(normalCount) * sizeof(float3)
                + static_cast<std::size_t>(texCoordCount) * sizeof(float2);
            runtimeModel->SourceIndexBytes =
                data->Indices32 != nullptr && data->Indices32->Length > 0
                    ? static_cast<std::size_t>(data->Indices32->Length) * sizeof(uint32_t)
                    : (data->Indices16 != nullptr && data->Indices16->Length > 0
                        ? static_cast<std::size_t>(data->Indices16->Length) * sizeof(uint16_t)
                        : 0);
            if (vertexCount > 0) {
                // Capture bounds from the same Real-valued positions uploaded by this renderer.
                float3 boundsMin = (*data->Positions)[0];
                float3 boundsMax = boundsMin;
                std::vector<Win32VertexPositionNormalUV> vertices(static_cast<std::size_t>(vertexCount));
                for (int32_t index = 0; index < vertexCount; index++) {
                    const float3& position = (*data->Positions)[index];
                    boundsMin.X = std::min(boundsMin.X, position.X);
                    boundsMin.Y = std::min(boundsMin.Y, position.Y);
                    boundsMin.Z = std::min(boundsMin.Z, position.Z);
                    boundsMax.X = std::max(boundsMax.X, position.X);
                    boundsMax.Y = std::max(boundsMax.Y, position.Y);
                    boundsMax.Z = std::max(boundsMax.Z, position.Z);
                    const float3& normal = (*data->Normals)[index];
                    const float2& texCoord = (*data->TexCoords)[index];

                    vertices[static_cast<std::size_t>(index)] = Win32VertexPositionNormalUV {
                        DirectX::XMFLOAT3(position.X.ToSingle(), position.Y.ToSingle(), position.Z.ToSingle()),
                        DirectX::XMFLOAT3(normal.X.ToSingle(), normal.Y.ToSingle(), normal.Z.ToSingle()),
                        DirectX::XMFLOAT2(texCoord.X.ToSingle(), texCoord.Y.ToSingle())
                    };
                }

                auto& retained=*runtimeModel->StaticGeometry;
                retained.Vertices.reserve(vertices.size());
                for(const auto& vertex:vertices)retained.Vertices.push_back({vertex.Position,vertex.Normal,vertex.UV});
                if(data->Indices32 && data->Indices32->Length>0)retained.Indices.assign(data->Indices32->Data,data->Indices32->Data+data->Indices32->Length);
                else if(data->Indices16 && data->Indices16->Length>0)retained.Indices.assign(data->Indices16->Data,data->Indices16->Data+data->Indices16->Length);
                else {retained.Indices.reserve(vertices.size());for(uint32_t i=0;i<vertices.size();++i)retained.Indices.push_back(i);}
                D3D11_BUFFER_DESC vertexBufferDescription {};
                vertexBufferDescription.ByteWidth = static_cast<UINT>(sizeof(Win32VertexPositionNormalUV) * vertices.size());
                vertexBufferDescription.Usage = D3D11_USAGE_DEFAULT;
                vertexBufferDescription.BindFlags = D3D11_BIND_VERTEX_BUFFER;

                D3D11_SUBRESOURCE_DATA vertexData {};
                vertexData.pSysMem = vertices.data();

                ThrowIfFailed(
                    Bootstrap.GetDevice()->CreateBuffer(&vertexBufferDescription, &vertexData, runtimeModel->VertexBuffer.GetAddressOf()),
                    "ID3D11Device::CreateBuffer failed for the Windows mesh vertex buffer.");
                runtimeModel->SetBounds(boundsMin, boundsMax);
                runtimeModel->VertexCount = static_cast<UINT>(vertices.size());
                runtimeModel->UploadContext = Bootstrap.GetDeviceContext();
                runtimeModel->VertexBufferBytes = vertexBufferDescription.ByteWidth;
            }

            if (data->Indices32 != nullptr && data->Indices32->Length > 0) {
                D3D11_BUFFER_DESC indexBufferDescription {};
                indexBufferDescription.ByteWidth = static_cast<UINT>(sizeof(uint32_t) * data->Indices32->Length);
                indexBufferDescription.Usage = D3D11_USAGE_DEFAULT;
                indexBufferDescription.BindFlags = D3D11_BIND_INDEX_BUFFER;

                D3D11_SUBRESOURCE_DATA indexData {};
                indexData.pSysMem = data->Indices32->Data;

                ThrowIfFailed(
                    Bootstrap.GetDevice()->CreateBuffer(&indexBufferDescription, &indexData, runtimeModel->IndexBuffer.GetAddressOf()),
                    "ID3D11Device::CreateBuffer failed for the Windows mesh 32-bit index buffer.");
                runtimeModel->IndexCount = static_cast<UINT>(data->Indices32->Length);
                runtimeModel->IndexFormat = DXGI_FORMAT_R32_UINT;
                runtimeModel->IndexBufferBytes = indexBufferDescription.ByteWidth;
            } else if (data->Indices16 != nullptr && data->Indices16->Length > 0) {
                D3D11_BUFFER_DESC indexBufferDescription {};
                indexBufferDescription.ByteWidth = static_cast<UINT>(sizeof(uint16_t) * data->Indices16->Length);
                indexBufferDescription.Usage = D3D11_USAGE_DEFAULT;
                indexBufferDescription.BindFlags = D3D11_BIND_INDEX_BUFFER;

                D3D11_SUBRESOURCE_DATA indexData {};
                indexData.pSysMem = data->Indices16->Data;

                ThrowIfFailed(
                    Bootstrap.GetDevice()->CreateBuffer(&indexBufferDescription, &indexData, runtimeModel->IndexBuffer.GetAddressOf()),
                    "ID3D11Device::CreateBuffer failed for the Windows mesh 16-bit index buffer.");
                runtimeModel->IndexCount = static_cast<UINT>(data->Indices16->Length);
                runtimeModel->IndexFormat = DXGI_FORMAT_R16_UINT;
                runtimeModel->IndexBufferBytes = indexBufferDescription.ByteWidth;
            }

            if (runtimeModel->VertexBufferBytes > 0 || runtimeModel->IndexBufferBytes > 0) {
                LiveModelBufferCount++;
                LiveModelVertexBufferBytes += runtimeModel->VertexBufferBytes;
                LiveModelIndexBufferBytes += runtimeModel->IndexBufferBytes;
            }

            RuntimeRenderDiagnostics::RecordAssetBuild(
                "model",
                modelId.raw(),
                "positions=" + std::to_string(positionCount)
                    + " normals=" + std::to_string(normalCount)
                    + " texcoords=" + std::to_string(texCoordCount)
                    + " source_vertex_bytes=" + std::to_string(runtimeModel->SourceVertexBytes)
                    + " source_index_bytes=" + std::to_string(runtimeModel->SourceIndexBytes)
                    + " vertex_buffer_bytes=" + std::to_string(runtimeModel->VertexBufferBytes)
                    + " index_buffer_bytes=" + std::to_string(runtimeModel->IndexBufferBytes)
                    + " live_model_buffers=" + std::to_string(LiveModelBufferCount)
                    + " live_model_vertex_buffer_bytes=" + std::to_string(LiveModelVertexBufferBytes)
                    + " live_model_index_buffer_bytes=" + std::to_string(LiveModelIndexBufferBytes),
                LiveModelBufferCount);

            if (!LoggedGeneratedCubeMeshData
                && modelId == "engine:model:cube"
                && data->Positions != nullptr
                && data->Normals != nullptr
                && data->Indices16 != nullptr
                && data->Positions->Length >= 20
                && data->Normals->Length >= 20
                && data->Indices16->Length >= 30) {
                LoggedGeneratedCubeMeshData = true;
                const float3& topVertex0 = (*data->Positions)[16];
                const float3& topVertex1 = (*data->Positions)[17];
                const float3& topVertex2 = (*data->Positions)[18];
                const float3& topVertex3 = (*data->Positions)[19];
                const float3& topNormal0 = (*data->Normals)[16];
                const float3& topNormal1 = (*data->Normals)[17];
                const float3& topNormal2 = (*data->Normals)[18];
                const float3& topNormal3 = (*data->Normals)[19];
                RuntimeRenderDiagnostics::WriteHostEvent(
                    "generated-cube-top-face",
                    "v16=" + std::to_string(topVertex0.X.ToDouble()) + "," + std::to_string(topVertex0.Y.ToDouble()) + "," + std::to_string(topVertex0.Z.ToDouble())
                        + " v17=" + std::to_string(topVertex1.X.ToDouble()) + "," + std::to_string(topVertex1.Y.ToDouble()) + "," + std::to_string(topVertex1.Z.ToDouble())
                        + " v18=" + std::to_string(topVertex2.X.ToDouble()) + "," + std::to_string(topVertex2.Y.ToDouble()) + "," + std::to_string(topVertex2.Z.ToDouble())
                        + " v19=" + std::to_string(topVertex3.X.ToDouble()) + "," + std::to_string(topVertex3.Y.ToDouble()) + "," + std::to_string(topVertex3.Z.ToDouble())
                        + " n16=" + std::to_string(topNormal0.X.ToDouble()) + "," + std::to_string(topNormal0.Y.ToDouble()) + "," + std::to_string(topNormal0.Z.ToDouble())
                        + " n17=" + std::to_string(topNormal1.X.ToDouble()) + "," + std::to_string(topNormal1.Y.ToDouble()) + "," + std::to_string(topNormal1.Z.ToDouble())
                        + " n18=" + std::to_string(topNormal2.X.ToDouble()) + "," + std::to_string(topNormal2.Y.ToDouble()) + "," + std::to_string(topNormal2.Z.ToDouble())
                        + " n19=" + std::to_string(topNormal3.X.ToDouble()) + "," + std::to_string(topNormal3.Y.ToDouble()) + "," + std::to_string(topNormal3.Z.ToDouble())
                        + " i24=" + std::to_string((*data->Indices16)[24])
                        + " i25=" + std::to_string((*data->Indices16)[25])
                        + " i26=" + std::to_string((*data->Indices16)[26])
                        + " i27=" + std::to_string((*data->Indices16)[27])
                        + " i28=" + std::to_string((*data->Indices16)[28])
                        + " i29=" + std::to_string((*data->Indices16)[29]));
            }
        }

        return runtimeModel;
    }

#if __has_include("PaintMaterialLayoutFactory.hpp")
    /// <summary>Registers the portable painted-paper contract using ordinary shader material binding and normal scene depth.</summary>
    RuntimeMaterial* Win32RenderManager3D::CreatePaintingMaterial(std::span<const uint8_t> vertex,std::span<const uint8_t> pixel) {
        if(vertex.empty()||pixel.empty()) throw std::invalid_argument("Painting material requires native shader bytecodes");
        if(MaterialShaderResources.contains("helengine.painting.face")) throw std::logic_error("Painting root material already registered");
        auto resource=std::make_unique<Win32ShaderResource>(); auto* device=Bootstrap.GetDevice();
        ThrowIfFailed(device->CreateVertexShader(vertex.data(),vertex.size(),nullptr,&resource->VertexShader),"Create paper vertex shader");
        ThrowIfFailed(device->CreatePixelShader(pixel.data(),pixel.size(),nullptr,&resource->PixelShader),"Create paper pixel shader");
        const auto elements=BuildDefaultInputElements();
        ThrowIfFailed(device->CreateInputLayout(elements.data(),static_cast<UINT>(elements.size()),vertex.data(),vertex.size(),&resource->InputLayout),"Create paper mesh layout");
        Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler;
        D3D11_SAMPLER_DESC description{}; description.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        description.AddressU=description.AddressV=description.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        description.ComparisonFunc=D3D11_COMPARISON_NEVER; description.MaxLOD=D3D11_FLOAT32_MAX;
        ThrowIfFailed(device->CreateSamplerState(&description,&sampler),"Create paper linear-clamp sampler");
        auto result=std::make_unique<ShaderRuntimeMaterial>();
        try {
            result->set_Id("helengine.painting.face"); result->SetLayout(PaintMaterialLayoutFactory::Create());
            result->SetRenderState(result->get_Layout()->get_RenderState()); result->set_LightingModel(RuntimeMaterialLightingModel::Unlit);
            result->set_CastsShadows(false); result->set_ReceivesShadows(false);
            MaterialShaderResources.emplace("helengine.painting.face",std::move(resource)); PaintingSamplerState=std::move(sampler);
        } catch(...) {result->Dispose(); throw;}
        return result.release();
    }
#endif

#if __has_include("PaintMaterialLayoutFactory.hpp")
    /// Retains already prepared shaders; layer creation performs no compiler work on the UI thread.
    void Win32RenderManager3D::RegisterTextureLayerShaders(std::span<const uint8_t> vertex,std::span<const uint8_t> pixel) {
        if(vertex.empty() || pixel.empty() || !TextureLayerVertex.empty())throw std::invalid_argument("Layer shaders require one initialization");
        if(!PaintingSamplerState) {
            D3D11_SAMPLER_DESC desc{};desc.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            desc.AddressU=desc.AddressV=desc.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;desc.MaxLOD=D3D11_FLOAT32_MAX;
            ThrowIfFailed(Bootstrap.GetDevice()->CreateSamplerState(&desc,&PaintingSamplerState),"Create default layer sampler");
        }
        TextureLayerVertex.assign(vertex.begin(),vertex.end());TextureLayerPixel.assign(pixel.begin(),pixel.end());
    }
    /// Creates a normal transparent material sampling the retained camera output with alpha exactly once.
    RuntimeMaterial* Win32RenderManager3D::CreateTextureLayerMaterial(RuntimeTexture* texture) {
        if(!texture || texture->get_IsDisposed() || !texture->get_IsPremultipliedAlpha() || !ResolveTextureResourceView(texture) || TextureLayerVertex.empty())
            throw std::invalid_argument("Layer material requires initialized shaders and a live premultiplied texture");
        if(!TextureLayerRoot) {
            auto resource=std::make_unique<Win32ShaderResource>();auto* device=Bootstrap.GetDevice();
            ThrowIfFailed(device->CreateVertexShader(TextureLayerVertex.data(),TextureLayerVertex.size(),nullptr,&resource->VertexShader),"Create layer vertex shader");
            ThrowIfFailed(device->CreatePixelShader(TextureLayerPixel.data(),TextureLayerPixel.size(),nullptr,&resource->PixelShader),"Create layer pixel shader");
            const auto elements=BuildDefaultInputElements();
            ThrowIfFailed(device->CreateInputLayout(elements.data(),UINT(elements.size()),TextureLayerVertex.data(),TextureLayerVertex.size(),&resource->InputLayout),"Create layer mesh layout");
            auto root=std::make_unique<ShaderRuntimeMaterial>();
            try {
                root->set_Id("helengine.texture.layer");root->SetLayout(PaintMaterialLayoutFactory::CreateTransparentLayer());root->SetRenderState(root->get_Layout()->get_RenderState());
                root->set_LightingModel(RuntimeMaterialLightingModel::Unlit);root->set_CastsShadows(false);root->set_ReceivesShadows(false);
                MaterialShaderResources.emplace("helengine.texture.layer",std::move(resource));
            }catch(...){root->Dispose();throw;}
            TextureLayerRoot=root.release();
        }
        auto* result=static_cast<ShaderRuntimeMaterial*>(TextureLayerRoot->CreateInstance());
        try {
            result->get_Properties()->SetTexture("BaseImage",texture);result->get_Properties()->SetTexture("Overlay",texture);
            const float values[]={1,1,1,1,0,1,1,1};Array<uint8_t> bytes(sizeof(values));std::memcpy(bytes.Data,values,sizeof(values));
            result->get_Properties()->SetConstantBufferData("PaperAppearance",&bytes);
        } catch(...){result->Dispose();delete result;throw;}
        return result;
    }
#endif

    RuntimeMaterial* Win32RenderManager3D::BuildMaterialFromRawAsset(ContentManager* assetContentManager, HeCppString materialAssetPath) {
        return ShaderRuntimeMaterialLoader::BuildMaterialFromRawAsset(this, assetContentManager, materialAssetPath);
    }

    /// Builds a runtime material placeholder that keeps the packaged material identity.
    RuntimeMaterial* Win32RenderManager3D::BuildMaterialFromRaw(ShaderMaterialAsset* materialAsset, ShaderAsset* shaderAsset) {
        if (materialAsset == nullptr) {
            throw new ArgumentNullException("materialAsset");
        }

        if (shaderAsset == nullptr) {
            throw new ArgumentNullException("shaderAsset");
        }

        if (String::IsNullOrWhiteSpace(materialAsset->ShaderAssetId)) {
            throw new InvalidOperationException("Material assets must reference a shader asset id.");
        }

        if (!String::Equals(materialAsset->ShaderAssetId, shaderAsset->get_Id(), StringComparison::Ordinal)) {
            throw new InvalidOperationException("Material asset shader id does not match the provided shader asset.");
        }

        HeCppString materialId = materialAsset->get_Id();
        if (materialId.empty()) {
            materialId = shaderAsset->get_Id();
        }

        ShaderRuntimeMaterial* shaderRuntimeMaterial = new ShaderRuntimeMaterial();
        RuntimeMaterial* runtimeMaterial = shaderRuntimeMaterial;
        runtimeMaterial->set_Id(materialId);
        // Match the managed standard-material loader; explicit unlit instances override this after cloning.
        runtimeMaterial->set_LightingModel(RuntimeMaterialLightingModel::MetalRoughPbr);
        runtimeMaterial->set_SupportsNormalMapping(!String::IsNullOrWhiteSpace(materialAsset->NormalTextureAssetId));
        runtimeMaterial->set_SupportsEmissive(!String::IsNullOrWhiteSpace(materialAsset->EmissiveTextureAssetId));
        runtimeMaterial->set_CastsShadows(materialAsset->CastsShadows);
        runtimeMaterial->set_ReceivesShadows(materialAsset->ReceivesShadows);
        MaterialLayout* layout = MaterialLayoutBuilder::Build(materialAsset, shaderAsset);
        shaderRuntimeMaterial->SetLayout(layout);
        runtimeMaterial->SetRenderState(materialAsset->RenderState);
        shaderRuntimeMaterial->ApplyConstantBufferDefaults(materialAsset->ConstantBuffers);
#if __has_include("StandardMaterialTextureBindingDefaults.hpp")
        StandardMaterialTextureBindingDefaults::Apply(shaderRuntimeMaterial, RenderManager2DBridge);
#endif

        std::size_t authoredConstantBufferCount = 0;
        std::size_t authoredConstantBufferBytes = 0;
        if (materialAsset->ConstantBuffers != nullptr) {
            authoredConstantBufferCount = static_cast<std::size_t>(materialAsset->ConstantBuffers->Length);
            for (int32_t constantBufferIndex = 0; constantBufferIndex < materialAsset->ConstantBuffers->Length; constantBufferIndex++) {
                MaterialConstantBufferAsset* constantBufferAsset = (*materialAsset->ConstantBuffers)[constantBufferIndex];
                if (constantBufferAsset == nullptr || constantBufferAsset->Data == nullptr) {
                    continue;
                }

                authoredConstantBufferBytes += static_cast<std::size_t>(constantBufferAsset->Data->Length);
            }
        }

        MaterialShaderResources[materialId.raw()] = std::make_unique<Win32ShaderResource>(BuildShaderResource(materialAsset, shaderAsset));
        if (!HasWrittenRenderSnapshot) {
            AppendRenderDiagnosticsLine(
                "3d.material_shader_asset_id=" + materialId + " shader_asset_id=" + shaderAsset->get_Id());
        }
        RuntimeRenderDiagnostics::RecordAssetBuild(
            "material",
            materialId.raw(),
            "shader_asset_id=" + shaderAsset->get_Id().raw()
                + " authored_constant_buffer_count=" + std::to_string(authoredConstantBufferCount)
                + " authored_constant_buffer_bytes=" + std::to_string(authoredConstantBufferBytes)
                + " live_material_shader_resources=" + std::to_string(MaterialShaderResources.size())
                + " live_material_constant_buffers=" + std::to_string(MaterialConstantBuffers.GetCount())
                + " live_material_constant_buffer_bytes=" + std::to_string(LiveMaterialConstantBufferBytes),
            MaterialShaderResources.size());
        return runtimeMaterial;
    }

    /// Returns the shader compile target consumed by the Windows DirectX11 bridge.
    ShaderCompileTarget Win32RenderManager3D::get_ShaderCompileTarget() {
        return ShaderCompileTarget::DirectX11;
    }

    /// Invalidates cached shader resources that were built from one shader asset.
    void Win32RenderManager3D::InvalidateShaderResources(HeCppString shaderAssetId, ShaderAsset* shaderAsset) {
        if (String::IsNullOrWhiteSpace(shaderAssetId)) {
            throw new ArgumentException("Shader asset id must be provided.", "shaderAssetId");
        }

        if (shaderAsset == nullptr) {
            throw new ArgumentNullException("shaderAsset");
        }

        MaterialShaderResources.clear();
    }

    /// Resolves the shader-backed runtime material required by the native DirectX11 material binding path.
    ShaderRuntimeMaterial* Win32RenderManager3D::RequireShaderRuntimeMaterial(RuntimeMaterial* material) {
        if (material == nullptr) {
            throw new ArgumentNullException("material");
        }

        return ShaderRuntimeMaterialAccess::Require(material);
    }

    /// Releases one runtime model previously created by the Windows renderer.
    void Win32RenderManager3D::ReleaseModel(RuntimeModel* model) {
        HELENGINE_TRACY_ZONE_N("Resource.ReleaseModel");
        if (model == nullptr) {
            throw std::invalid_argument("Runtime model must be provided for release.");
        }

        auto* win32Model = dynamic_cast<Win32RuntimeModel*>(model);
        if (!win32Model) {
            throw std::invalid_argument("The model does not belong to the Windows renderer.");
        }
        for (const auto& entry : AnimationGpuSkins) {
            if (entry.second->GetTarget() == std::addressof(win32Model->VertexBuffer)) {
                throw std::logic_error("Detach the GPU skin before releasing its runtime model instance");
            }
        }
        const std::string modelId = model->get_Id().raw();
        RuntimeRenderDiagnostics::RecordAssetReleaseRequested(
            "model",
            modelId,
            "renderer=windows vertex_buffer_bytes=" + std::to_string(win32Model != nullptr ? win32Model->VertexBufferBytes : 0)
                + " index_buffer_bytes=" + std::to_string(win32Model != nullptr ? win32Model->IndexBufferBytes : 0)
                + " source_vertex_bytes=" + std::to_string(win32Model != nullptr ? win32Model->SourceVertexBytes : 0)
                + " source_index_bytes=" + std::to_string(win32Model != nullptr ? win32Model->SourceIndexBytes : 0));
        if (win32Model != nullptr) {
            if (win32Model->VertexBufferBytes > 0 || win32Model->IndexBufferBytes > 0) {
                if (LiveModelBufferCount > 0) {
                    LiveModelBufferCount--;
                }
                if (LiveModelVertexBufferBytes >= win32Model->VertexBufferBytes) {
                    LiveModelVertexBufferBytes -= win32Model->VertexBufferBytes;
                } else {
                    LiveModelVertexBufferBytes = 0;
                }
                if (LiveModelIndexBufferBytes >= win32Model->IndexBufferBytes) {
                    LiveModelIndexBufferBytes -= win32Model->IndexBufferBytes;
                } else {
                    LiveModelIndexBufferBytes = 0;
                }
            }
            win32Model->VertexBuffer.Reset();
            win32Model->IndexBuffer.Reset();
            win32Model->VertexCount = 0;
            win32Model->IndexCount = 0;
            win32Model->IndexFormat = DXGI_FORMAT_UNKNOWN;
            win32Model->VertexBufferBytes = 0;
            win32Model->IndexBufferBytes = 0;
        }

        // The scene table releases the final owner. Static batches retain their
        // own shared geometry while Core disposes submeshes and deletes the model.
        ::RenderManager3D::ReleaseModel(model);
        RuntimeRenderDiagnostics::RecordAssetReleaseCompleted(
            "model",
            modelId,
            "renderer=windows live_model_buffers=" + std::to_string(LiveModelBufferCount)
                + " live_model_vertex_buffer_bytes=" + std::to_string(LiveModelVertexBufferBytes)
                + " live_model_index_buffer_bytes=" + std::to_string(LiveModelIndexBufferBytes));
    }

    /// Releases one runtime material previously created by the Windows renderer.
    void Win32RenderManager3D::ReleaseMaterial(RuntimeMaterial* material) {
        if (material == nullptr) {
            throw std::invalid_argument("Runtime material must be provided for release.");
        }

        PreparedMaterials.Invalidate(material);

        LiveMaterialConstantBufferBytes=MaterialConstantBuffers.GetRetainedBytes();
        for(auto& registration : CameraToonPasses) registration.second->RemoveMaterialEffects(material);

        const std::string materialId = material->get_Id().raw();
        RuntimeRenderDiagnostics::RecordAssetReleaseRequested("material", materialId, "renderer=windows");
        if (!materialId.empty()) {
            MaterialShaderResources.erase(materialId);
        }

        RuntimeRenderDiagnostics::RecordAssetReleaseCompleted(
            "material",
            materialId,
            "renderer=windows material_shader_resources=" + std::to_string(MaterialShaderResources.size())
                + " material_constant_buffers=" + std::to_string(MaterialConstantBuffers.GetCount())
                + " material_constant_buffer_bytes=" + std::to_string(LiveMaterialConstantBufferBytes));
    }

    /// Flushes any deferred Windows runtime asset releases.
    void Win32RenderManager3D::FlushReleasedAssets() {
        PreparedMaterials.Clear();
        MaterialConstantBuffers.Clear();
        LiveMaterialConstantBufferBytes = 0;
        HasWrittenRenderSnapshot = false;
        Logged3DVisitCount = 0;
        HasWritten2DSummary = false;
        HasWritten2DDraw = false;
        Logged2DVisitCount = 0;
        Logged2DRectCount = 0;
        Logged2DTextCount = 0;
        Logged2DSpriteCount = 0;
        Logged2DTextEarlyReturnCount = 0;
        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        if (context != nullptr) {
            context->ClearState();
            context->Flush();
        }
        RuntimeRenderDiagnostics::WriteHostEvent("asset-release", "Win32RenderManager3D flushed released assets.");
    }

    /// Releases Windows renderer-owned 3D resources.
    void Win32RenderManager3D::Dispose() {
        while (!ColorLayerTargets.empty()) ReleaseCameraColorCache(ColorLayerTargets.begin()->first);
        if(TextureLayerRoot) { TextureLayerRoot->Dispose();delete TextureLayerRoot;TextureLayerRoot=nullptr; }
        TextureLayerVertex.clear();TextureLayerPixel.clear();

        ClearSceneInk();
#ifdef HELENGINE_LIGHTMAP
        ClearSceneLightmap();
#endif
        ClearSceneSsgi();
#ifdef HELENGINE_VOXEL_GI
        ClearSceneGi();
#endif
        ShaderCompilation.reset();
        PipelinePrepared=false;
        ActiveToonPass = nullptr;
        for(const auto& camera:CameraTemporalIds) {Bootstrap.GetDlss().ReleaseViewport(camera.second);Bootstrap.RemoveDlssScaleBounds(camera.second);}
        CameraTemporalPasses.clear();CameraTemporalIds.clear();NativeResolutionEntities.clear();ActiveTemporalPass=nullptr;
        StaticQueues.clear();ActiveStaticQueue=nullptr;SubmittedStaticBatch=nullptr;
        CameraToonPasses.clear(); CameraCropSources.clear(); CameraDepthOccluders.clear(); DepthOccluderBlend.Reset();
        MaterialShaderResources.clear();
        PreparedMaterials.Clear();
        MaterialConstantBuffers.Clear();
        LiveModelBufferCount = 0;
        LiveModelVertexBufferBytes = 0;
        LiveModelIndexBufferBytes = 0;
        LiveMaterialConstantBufferBytes = 0;
        ForwardLightConstantBuffer.Reset();
        ShadowConstantBuffer.Reset();
        TextureSamplerState.Reset();
        WhiteTextureFallbackShaderResourceView.Reset();
        WhiteTextureFallback.Reset();
        ShadowSamplerState.Reset();
        DiagnosticVertexShader.Reset();
        DiagnosticPixelShader.Reset();
        DiagnosticInputLayout.Reset();
        InputLayout.Reset();
        ShadowInputLayout.Reset();
        TransformBuffer.Reset();
        ShadowTransformBuffer.Reset();
        DebugTriangleBuffer.Reset();
        MaterialRasterizers.Reset();
        MaterialOutputs.Reset();
        DepthStencilState.Reset();
        ShadowRasterizerState.Reset();
        InkShadowRasterizerState.Reset();
        ShadowDepthStencilState.Reset();
        ShadowVertexShader.Reset();
        ShadowPixelShader.Reset();
        ShadowMapTexture.Reset();
        ShadowMapShaderResourceView.Reset();
        ShadowMapDepthStencilView.Reset();
    }

    /// Draws cameras assigned to the selected host view in camera order, retaining shared cameras.
    void Win32RenderManager3D::Draw() {
        LastSurfaceDrawCalls = 0;
        StaticSourceDraws=0;StaticBatchDraws=0;StaticBatchRebuilds=0;
        if (!IsAlphaModeConfigured) {
            throw std::logic_error("The Windows 3D render bridge alpha mode must be configured before the first Draw.");
        }

        RenderManager3D::Draw();
#ifdef HELENGINE_LIGHTMAP
        if(SceneLightmap) SceneLightmap->Update(Bootstrap.GetDevice());
#endif
#ifdef HELENGINE_VOXEL_GI
        if(SceneGi) SceneGi->Update(Bootstrap.GetDeviceContext());
#endif
        const bool pipelineReady=EnsurePipelineState();
        const bool ssgiReady=!pipelineReady || UpdateSceneSsgi();
        const bool inkReady=!pipelineReady || UpdateSceneInkCapture();
#ifdef HELENGINE_VOXEL_GI
        if(pipelineReady) UpdateSceneGiUsage();
#endif
        OutputReadiness.Begin(pipelineReady && ssgiReady && inkReady);
        if (!HasWrittenRenderSnapshot) {
            AppendRenderSnapshotLine("draw begin");
            AppendRenderDiagnosticsLine("3d.draw begin");
        }

        if (Core::get_Instance() == nullptr || Core::get_Instance()->get_ObjectManager() == nullptr) {
            if (OutputBootstrap == &Bootstrap) ComposedFrame.Release();
            OutputReadiness.ObservePass(false);
            ClearBackBuffer(0.0f, 0.0f, 0.0f, 1.0f);
            if(OutputBootstrap==&Bootstrap) {
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Main.SourceDraws",static_cast<int64_t>(StaticSourceDraws));
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Main.Draws",static_cast<int64_t>(StaticBatchDraws));
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Main.Rebuilds",static_cast<int64_t>(StaticBatchRebuilds));
        } else {
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Glass.SourceDraws",static_cast<int64_t>(StaticSourceDraws));
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Glass.Draws",static_cast<int64_t>(StaticBatchDraws));
        }
        if (RenderManager2DBridge) RenderManager2DBridge->RenderDebugBuildIndicator();
            HasWrittenRenderSnapshot = true;
            return;
        }

        List<ICamera*>* cameras = Core::get_Instance()->get_ObjectManager()->get_Cameras();
        if (cameras == nullptr || cameras->Count() == 0) {
            if (OutputBootstrap == &Bootstrap) ComposedFrame.Release();
            OutputReadiness.ObservePass(false);
            if (!HasWrittenRenderSnapshot) {
                AppendRenderSnapshotLine("camera count=0");
                AppendRenderDiagnosticsLine("3d.camera_count=0");
            }

            ClearBackBuffer(0.0f, 0.0f, 0.0f, 1.0f);
            if(OutputBootstrap==&Bootstrap) {
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Main.SourceDraws",static_cast<int64_t>(StaticSourceDraws));
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Main.Draws",static_cast<int64_t>(StaticBatchDraws));
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Main.Rebuilds",static_cast<int64_t>(StaticBatchRebuilds));
        } else {
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Glass.SourceDraws",static_cast<int64_t>(StaticSourceDraws));
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Glass.Draws",static_cast<int64_t>(StaticBatchDraws));
        }
        if (RenderManager2DBridge) RenderManager2DBridge->RenderDebugBuildIndicator();
            HasWrittenRenderSnapshot = true;
            return;
        }

        if (!HasWrittenRenderSnapshot) {
            AppendRenderSnapshotLine("camera count=" + std::to_string(cameras->Count()));
            AppendRenderDiagnosticsLine("3d.camera_count=" + std::to_string(cameras->Count()));
        }

        if(OutputBootstrap==&Bootstrap) {
            const bool hdr=OutputBootstrap->IsHdrOutput();
            const float white=OutputBootstrap->GetSdrWhiteScale();
            if(hdr!=ColorCacheHdr || white!=ColorCacheWhiteScale) {
                while(!ColorLayerTargets.empty()) ReleaseCameraColorCache(ColorLayerTargets.begin()->first);
                ComposedFrame.Release();ColorCacheHdr=hdr;ColorCacheWhiteScale=white;
            }
        }
        const bool compositionEligible = BuildCompositionKey(cameras, CompositionKey);
        if(OutputBootstrap==&Bootstrap) {
            const uint64_t pixels=uint64_t(OutputBootstrap->GetWidth())*OutputBootstrap->GetHeight();
            CompositionReserveBytes=compositionEligible && pixels<=4ull*1024*1024 ? pixels*(ColorCacheHdr?8:4) : 0;
            if(ComposedFrame.GetAllocatedBytes()>CompositionReserveBytes) ComposedFrame.Release();
            while(ColorLayerBytes>64ull*1024*1024-CompositionReserveBytes) ReleaseCameraColorCache(ColorLayerTargets.begin()->first);
        }
        if (compositionEligible && OutputReadiness.IsComplete()) {
            auto output = GetCompositionOutput();
            if (ComposedFrame.Restore(Bootstrap.GetDeviceContext(), output.Get(), CompositionKey)) {
                // The exact color image is complete; authored clears/depth remain available on the next full draw.
                OutputReadiness.ObservePass(true);
                RenderManager2DBridge->RenderDebugBuildIndicator();
                HasWrittenRenderSnapshot = true;
                return;
            }
        }
        // Keep the bounded allocation through ordinary content changes (including the FPS label).
        // A new retained layer releases this storage first if it needs that part of the shared budget.
        if (OutputBootstrap == &Bootstrap) ComposedFrame.Invalidate();

        bool renderedAnyCamera = false;
        bool clearedColorBuffer = false;
        for (int32_t index = 0; index < cameras->Count(); index++) {
            ICamera* camera = (*cameras)[index];
            if (camera == nullptr || camera->get_Parent() == nullptr || !camera->get_Parent()->get_IsHierarchyEnabled()) {
                continue;
            }

            if (camera->get_RenderTarget() != nullptr) {
                if(OutputBootstrap != &Bootstrap) continue;
                ActiveRenderTarget = RenderManager2DBridge->SelectCameraTarget(camera->get_RenderTarget());
                try {
                    RenderCamera(camera, camera->get_ClearSettings().get_ClearColorEnabled());
                    Bootstrap.GetDeviceContext()->OMSetRenderTargets(0, nullptr, nullptr);
                    if(ActiveRenderTarget->GenerateMips) Bootstrap.GetDeviceContext()->GenerateMips(ActiveRenderTarget->ShaderResourceView.Get());
                    RenderManager2DBridge->NotifyTextureContentChanged();
                } catch(...) {
                    ActiveRenderTarget=nullptr;RenderManager2DBridge->SelectCameraTarget(nullptr);throw;
                }
                ActiveRenderTarget=nullptr;RenderManager2DBridge->SelectCameraTarget(nullptr);
                continue;
            }
            if (!IsCameraVisibleInWindow(camera, get_RenderWindowHandle())) {
                continue;
            }

            if (!RenderCachedColorLayer(camera, !clearedColorBuffer)
                && !RenderCamera(camera, !clearedColorBuffer)) continue;
            clearedColorBuffer = true;
            renderedAnyCamera = true;
        }

        if (!renderedAnyCamera) {
            OutputReadiness.ObservePass(false);
            ClearBackBuffer(0.0f, 0.0f, 0.0f, 1.0f);
        }

        if (renderedAnyCamera && compositionEligible && OutputReadiness.IsComplete()
            && BuildCompositionKey(cameras, VerifiedCompositionKey) && CompositionKey == VerifiedCompositionKey) {
            // Capturing before the final debug indicator keeps that independent overlay live on every frame.
            auto output = GetCompositionOutput();
            const uint64_t remainingBytes = ColorLayerBytes < 64ull * 1024 * 1024 ? 64ull * 1024 * 1024 - ColorLayerBytes : 0;
            ComposedFrame.Capture(Bootstrap.GetDevice(), Bootstrap.GetDeviceContext(), output.Get(), CompositionKey, remainingBytes);
        }

        if(OutputBootstrap==&Bootstrap) {
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Main.SourceDraws",static_cast<int64_t>(StaticSourceDraws));
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Main.Draws",static_cast<int64_t>(StaticBatchDraws));
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Main.Rebuilds",static_cast<int64_t>(StaticBatchRebuilds));
        } else {
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Glass.SourceDraws",static_cast<int64_t>(StaticSourceDraws));
            HELENGINE_TRACY_PLOT("Render.StaticBatch.Glass.Draws",static_cast<int64_t>(StaticBatchDraws));
        }
        if (RenderManager2DBridge) RenderManager2DBridge->RenderDebugBuildIndicator();
        HasWrittenRenderSnapshot = true;
    }

    /// Requires completed camera passes and the shared 2D pipeline before an output can authorize host input.
    bool Win32RenderManager3D::IsOutputReady() const {
        return OutputReadiness.IsComplete() && RenderManager2DBridge!=nullptr && RenderManager2DBridge->IsPipelineReady();
    }

    void Win32RenderManager3D::BeginStaticDrawables(ICamera* camera,int pass) {
        if(ActiveStaticQueue)throw std::logic_error("Static batch traversals cannot overlap.");
        ActiveStaticQueue=&StaticQueues[camera][pass];ActiveStaticQueue->Begin();
    }
    void Win32RenderManager3D::EndStaticDrawables() {
        FlushStaticDrawables();ActiveStaticQueue->End();ActiveStaticQueue=nullptr;
    }
    bool Win32RenderManager3D::QueueStaticDrawable(IDrawable3D* drawable) {
        if(!ActiveStaticQueue || SubmittedStaticBatch || !ActiveToonPass || InkCaptureActive || SsgiCaptureActive || DepthOccluderActive || IsShadowPassActive)return false;
#ifdef HELENGINE_LIGHTMAP
        if(SceneLightmap)return false;
#endif
        auto* entity=drawable->get_Parent();if(!entity->get_Static())return false;
        const auto world=StoreMatrix(entity->get_WorldTransformMatrix());
        const float determinant=DirectX::XMVectorGetX(DirectX::XMMatrixDeterminant(DirectX::XMLoadFloat4x4(&world)));
        if(!std::isfinite(determinant) || std::abs(determinant)<1e-20f)return false;
        auto* model=static_cast<Win32RuntimeModel*>(drawable->get_Model());if(!model || !model->StaticGeometry)return false;
        auto* materials=drawable->get_Materials();const int count=ResolveRuntimeSubmeshCount(model);
        std::vector<DirectX11StaticMeshItem> items;std::vector<std::string> keys;
        for(int slot=0;slot<count;++slot) {
            auto* material=ResolveRuntimeMaterialForSubmesh(materials,slot);
            if(!material || !material->get_RenderState())return false;
            auto* state=material->get_RenderState();
            if(state->get_BlendMode()!=MaterialBlendMode::Opaque || !state->get_DepthTestEnabled() || !state->get_DepthWriteEnabled())return false;
            const auto style=ActiveToonPass->GetStaticBatchStyle(material);if(style[6]>0.5f)return false;
            auto* submesh=ResolveRuntimeSubmesh(model,slot);
            if(ResolveDirectXTopology(submesh)!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST)return false;
            const auto& prepared=GetPreparedMaterial(RequireShaderRuntimeMaterial(material));if(!prepared.HasStaticBaseColor)return false;
            std::string key;const int flags[]={static_cast<int>(state->get_CullMode()),static_cast<int>(material->get_LightingModel()),material->get_ReceivesShadows()?1:0,material->get_SupportsEmissive()?1:0,static_cast<int>(drawable->get_RenderOrder3D())};
            key.append(reinterpret_cast<const char*>(flags),sizeof(flags));key.append(reinterpret_cast<const char*>(style.data()),sizeof(style));
            key.append(reinterpret_cast<const char*>(&prepared.StaticBaseColor[3]),sizeof(float));
            const auto constantsCount=prepared.Constants.size();key.append(reinterpret_cast<const char*>(&constantsCount),sizeof(constantsCount));
            for(const auto& binding:prepared.Constants) {
                if(binding.Slot==3)continue;
                const auto* buffer=binding.Buffer?binding.Buffer->Get():nullptr;
                key.append(reinterpret_cast<const char*>(&binding.Slot),sizeof(binding.Slot));key.append(reinterpret_cast<const char*>(&buffer),sizeof(buffer));
            }
            const auto texturesCount=prepared.Textures.size();key.append(reinterpret_cast<const char*>(&texturesCount),sizeof(texturesCount));
            for(const auto& binding:prepared.Textures) {
                key.append(reinterpret_cast<const char*>(&binding.Slot),sizeof(binding.Slot));key.append(reinterpret_cast<const char*>(&binding.Value),sizeof(binding.Value));key.append(reinterpret_cast<const char*>(&binding.DiffuseFallback),sizeof(binding.DiffuseFallback));
            }
            DirectX11StaticMeshItem item;item.Source=model->StaticGeometry;item.Owner=drawable;item.MaterialSlot=slot;
            const auto first=ResolveRuntimeSubmeshStart(submesh),elements=ResolveRuntimeSubmeshElementCount(submesh,model);
            if(first<0 || elements<=0 || elements%3!=0)return false;
            item.First=static_cast<uint32_t>(first);item.Count=static_cast<uint32_t>(elements);item.World=world;
            std::memcpy(&item.Color,prepared.StaticBaseColor,sizeof(item.Color));item.Part=ActiveToonPass->GetStaticBatchPart(drawable);
            items.push_back(std::move(item));keys.push_back(std::move(key));
        }
        for(size_t i=0;i<items.size();++i)ActiveStaticQueue->Add(std::move(keys[i]),items[i]);
        return !items.empty();
    }
    void Win32RenderManager3D::FlushStaticDrawables() {
        if(!ActiveStaticQueue || SubmittedStaticBatch)return;
        for(auto* group:ActiveStaticQueue->Pending) {
            const auto previousRebuilds=group->Batch.Rebuilds;
            group->Batch.Update(Bootstrap.GetDevice(),group->Pending);
            if(TemporalMotionPass && ActiveTemporalPass && previousRebuilds!=group->Batch.Rebuilds)ActiveTemporalPass->InvalidateStaticBatch(&group->Batch);
            StaticBatchRebuilds+=group->Batch.Rebuilds-previousRebuilds;
            SubmittedStaticBatch=&group->Batch;
            try {Visit(static_cast<IDrawable3D*>(const_cast<void*>(group->Pending.front().Owner)));}
            catch(...){SubmittedStaticBatch=nullptr;throw;}
            StaticSourceDraws+=group->Pending.size();++StaticBatchDraws;SubmittedStaticBatch=nullptr;
        }
        if(!ActiveStaticQueue->Pending.empty())ActiveStaticQueue->Barrier();
    }
    /// Draws one queued mesh for the currently active camera.
    void Win32RenderManager3D::Visit(IDrawable3D* drawable) {
        if (IsShadowPassActive) {
            DrawDirectionalShadowCaster(drawable, CurrentShadowViewProjection);
            return;
        }

        HELENGINE_TRACY_ZONE_N("D3D11.MainDraw");
        HELENGINE_TRACY_GPU_ZONE_N("D3D11.MainDraw");

        if (drawable == nullptr || drawable->get_Parent() == nullptr || !drawable->get_Parent()->get_IsHierarchyEnabled()) {
            return;
        }

        if(ActiveTemporalPass && !InkCaptureActive && !SsgiCaptureActive && IsNativeResolutionDrawable(drawable)!=NativeResolutionPass) return;
        if(!SubmittedStaticBatch && ActiveStaticQueue){if(QueueStaticDrawable(drawable))return;FlushStaticDrawables();}
        RuntimeModel* modelBase = drawable->get_Model();
        if (modelBase == nullptr) {
            return;
        }

        HELENGINE_TRACY_DETAIL_GPU("Mesh/model=" + modelBase->get_Id().raw()
            + "/layer=" + std::to_string(drawable->get_Parent()->get_LayerMask())
            + (DepthOccluderActive ? "/depth-only" : "/color"));
        auto* model = static_cast<Win32RuntimeModel*>(modelBase);
        if (!model->VertexBuffer) {
            return;
        }

        Array<RuntimeMaterial*>* runtimeMaterials = drawable->get_Materials();
        RuntimeMaterial* snapshotRuntimeMaterial = ResolveRuntimeMaterialForSubmesh(runtimeMaterials, 0);
        RuntimeMaterial* snapshotRootMaterial = snapshotRuntimeMaterial != nullptr ? snapshotRuntimeMaterial->ResolveRootMaterial() : nullptr;

        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        const UINT stride = SubmittedStaticBatch ? sizeof(DirectX11StaticMeshBatch::Vertex) : sizeof(Win32VertexPositionNormalUV);
        const UINT offset = 0;
        ID3D11Buffer* vertexBuffer = SubmittedStaticBatch ? SubmittedStaticBatch->Vertices.Get() : model->VertexBuffer.Get();
        context->IASetVertexBuffers(0, 1, &vertexBuffer, &stride, &offset);

        if (SubmittedStaticBatch || (model->IndexBuffer && model->IndexCount > 0)) {
            context->IASetIndexBuffer(SubmittedStaticBatch ? SubmittedStaticBatch->Indices.Get() : model->IndexBuffer.Get(), SubmittedStaticBatch ? DXGI_FORMAT_R32_UINT : model->IndexFormat, 0);
        }

        Entity* parent = drawable->get_Parent();
        const char* visitStage = "begin";
        if (!HasWrittenPlazaTowerViewDebug && IsDirectionalShadowCentralTower(parent)) {
            HasWrittenPlazaTowerViewDebug = true;
            const float3 entityPosition = parent->get_Position();
            const float3 entityScale = parent->get_Scale();
            const float4 entityOrientation = parent->get_Orientation();
            const float3 cameraToTower = float3::Normalize(CurrentCameraPosition - entityPosition);
            const float3 positiveX = float4::RotateVector(float3(1.0f, 0.0f, 0.0f), entityOrientation);
            const float3 negativeX = float4::RotateVector(float3(-1.0f, 0.0f, 0.0f), entityOrientation);
            const float3 positiveZ = float4::RotateVector(float3(0.0f, 0.0f, 1.0f), entityOrientation);
            const float3 negativeZ = float4::RotateVector(float3(0.0f, 0.0f, -1.0f), entityOrientation);
            AppendRenderDiagnosticsLine(
                "PlazaTowerViewDebug position="
                + std::to_string(entityPosition.X.ToDouble()) + ","
                + std::to_string(entityPosition.Y.ToDouble()) + ","
                + std::to_string(entityPosition.Z.ToDouble())
                + " scale="
                + std::to_string(entityScale.X.ToDouble()) + ","
                + std::to_string(entityScale.Y.ToDouble()) + ","
                + std::to_string(entityScale.Z.ToDouble())
                + " cameraToTower="
                + std::to_string(cameraToTower.X.ToDouble()) + ","
                + std::to_string(cameraToTower.Y.ToDouble()) + ","
                + std::to_string(cameraToTower.Z.ToDouble())
                + " pxView=" + std::to_string(float3::Dot(positiveX, cameraToTower).ToDouble())
                + " nxView=" + std::to_string(float3::Dot(negativeX, cameraToTower).ToDouble())
                + " pzView=" + std::to_string(float3::Dot(positiveZ, cameraToTower).ToDouble())
                + " nzView=" + std::to_string(float3::Dot(negativeZ, cameraToTower).ToDouble()));
        }
        float4 orientation = parent->get_Orientation();
        float3 scale = parent->get_Scale();
        float3 position = parent->get_Position();

        ::float4x4 world = SubmittedStaticBatch ? ::float4x4::get_Identity() : parent->get_WorldTransformMatrix();

        if (GroundCubeProbeGroundDebugCount < 16 && IsGroundCubeProbeGround(parent)) {
            HasWrittenGroundCubeProbeGroundDebug = true;
            GroundCubeProbeGroundDebugCount++;
            AppendRenderDiagnosticsLine(
                "ProbeGround frame=" + std::to_string(GroundCubeProbeGroundDebugCount)
                + " world position="
                + std::to_string(position.X.ToDouble()) + "," + std::to_string(position.Y.ToDouble()) + "," + std::to_string(position.Z.ToDouble())
                + " scale="
                + std::to_string(scale.X.ToDouble()) + "," + std::to_string(scale.Y.ToDouble()) + "," + std::to_string(scale.Z.ToDouble())
                + " orientation="
                + std::to_string(orientation.X.ToDouble()) + "," + std::to_string(orientation.Y.ToDouble()) + "," + std::to_string(orientation.Z.ToDouble()) + "," + std::to_string(orientation.W.ToDouble())
                + " rows="
                + "[" + std::to_string(world.M11.ToDouble()) + "," + std::to_string(world.M12.ToDouble()) + "," + std::to_string(world.M13.ToDouble()) + "," + std::to_string(world.M14.ToDouble()) + "]"
                + "[" + std::to_string(world.M21.ToDouble()) + "," + std::to_string(world.M22.ToDouble()) + "," + std::to_string(world.M23.ToDouble()) + "," + std::to_string(world.M24.ToDouble()) + "]"
                + "[" + std::to_string(world.M31.ToDouble()) + "," + std::to_string(world.M32.ToDouble()) + "," + std::to_string(world.M33.ToDouble()) + "," + std::to_string(world.M34.ToDouble()) + "]"
                + "[" + std::to_string(world.M41.ToDouble()) + "," + std::to_string(world.M42.ToDouble()) + "," + std::to_string(world.M43.ToDouble()) + "," + std::to_string(world.M44.ToDouble()) + "]");
            List<Component*>* components = parent->get_Components();
#if HE_WINDOWS_HAS_RUNTIME_PHYSICS_DEBUG_TYPES
            for (int componentIndex = 0; componentIndex < components->Count(); componentIndex++) {
                Component* component = components->get_Item(componentIndex);
                if (RigidBody3DComponent* rigidBody = dynamic_cast<RigidBody3DComponent*>(component)) {
                    const float3 linearVelocity = rigidBody->get_LinearVelocity();
                    const float3 angularVelocity = rigidBody->get_AngularVelocity();
                    AppendRenderDiagnosticsLine(
                        "ProbeGround rigidbody kind=" + std::to_string(static_cast<int>(rigidBody->get_BodyKind()))
                        + " gravity=" + std::to_string(rigidBody->get_UseGravity() ? 1 : 0)
                        + " mass=" + std::to_string(rigidBody->get_Mass())
                        + " linear=" + std::to_string(linearVelocity.X) + "," + std::to_string(linearVelocity.Y) + "," + std::to_string(linearVelocity.Z)
                        + " angular=" + std::to_string(angularVelocity.X) + "," + std::to_string(angularVelocity.Y) + "," + std::to_string(angularVelocity.Z));
                } else if (BoxCollider3DComponent* boxCollider = dynamic_cast<BoxCollider3DComponent*>(component)) {
                    const float3 sizeValue = boxCollider->get_Size();
                    AppendRenderDiagnosticsLine(
                        "ProbeGround collider size="
                        + std::to_string(sizeValue.X) + "," + std::to_string(sizeValue.Y) + "," + std::to_string(sizeValue.Z)
                        + " layer=" + std::to_string(boxCollider->get_CollisionLayer())
                        + " mask=" + std::to_string(boxCollider->get_CollisionMask())
                        + " trigger=" + std::to_string(boxCollider->get_IsTrigger() ? 1 : 0));
                }
            }
#endif
        }

        int probeCubeSlotIndex = -1;
        if (IsGroundCubeProbeCube(parent)) {
            probeCubeSlotIndex = GetOrCreateProbeCubeDebugSlot(parent);
        }

        if (probeCubeSlotIndex >= 0
            && GroundCubeProbeCubeDebugCount < (MaxProbeCubeDebugFrameCount * MaxProbeCubeDebugSlotCount)
            && ProbeCubeDebugSlots[static_cast<std::size_t>(probeCubeSlotIndex)].FrameCount < MaxProbeCubeDebugFrameCount) {
            HasWrittenGroundCubeProbeCubeDebug = true;
            GroundCubeProbeCubeDebugCount++;
            ProbeCubeDebugSlots[static_cast<std::size_t>(probeCubeSlotIndex)].FrameCount++;
            AppendRenderDiagnosticsLine(
                "ProbeCube[" + std::to_string(probeCubeSlotIndex) + "] frame=" + std::to_string(ProbeCubeDebugSlots[static_cast<std::size_t>(probeCubeSlotIndex)].FrameCount)
                + " material=" + (snapshotRootMaterial != nullptr ? snapshotRootMaterial->get_Id().raw() : std::string("<null>"))
                + " world position="
                + std::to_string(position.X.ToDouble()) + "," + std::to_string(position.Y.ToDouble()) + "," + std::to_string(position.Z.ToDouble())
                + " scale="
                + std::to_string(scale.X.ToDouble()) + "," + std::to_string(scale.Y.ToDouble()) + "," + std::to_string(scale.Z.ToDouble())
                + " orientation="
                + std::to_string(orientation.X.ToDouble()) + "," + std::to_string(orientation.Y.ToDouble()) + "," + std::to_string(orientation.Z.ToDouble()) + "," + std::to_string(orientation.W.ToDouble())
                + " rows="
                + "[" + std::to_string(world.M11.ToDouble()) + "," + std::to_string(world.M12.ToDouble()) + "," + std::to_string(world.M13.ToDouble()) + "," + std::to_string(world.M14.ToDouble()) + "]"
                + "[" + std::to_string(world.M21.ToDouble()) + "," + std::to_string(world.M22.ToDouble()) + "," + std::to_string(world.M23.ToDouble()) + "," + std::to_string(world.M24.ToDouble()) + "]"
                + "[" + std::to_string(world.M31.ToDouble()) + "," + std::to_string(world.M32.ToDouble()) + "," + std::to_string(world.M33.ToDouble()) + "," + std::to_string(world.M34.ToDouble()) + "]"
                + "[" + std::to_string(world.M41.ToDouble()) + "," + std::to_string(world.M42.ToDouble()) + "," + std::to_string(world.M43.ToDouble()) + "," + std::to_string(world.M44.ToDouble()) + "]");
            List<Component*>* components = parent->get_Components();
#if HE_WINDOWS_HAS_RUNTIME_PHYSICS_DEBUG_TYPES
            for (int componentIndex = 0; componentIndex < components->Count(); componentIndex++) {
                Component* component = components->get_Item(componentIndex);
                if (RigidBody3DComponent* rigidBody = dynamic_cast<RigidBody3DComponent*>(component)) {
                    const float3 linearVelocity = rigidBody->get_LinearVelocity();
                    const float3 angularVelocity = rigidBody->get_AngularVelocity();
                    AppendRenderDiagnosticsLine(
                        "ProbeCube[" + std::to_string(probeCubeSlotIndex) + "] rigidbody kind=" + std::to_string(static_cast<int>(rigidBody->get_BodyKind()))
                        + " gravity=" + std::to_string(rigidBody->get_UseGravity() ? 1 : 0)
                        + " mass=" + std::to_string(rigidBody->get_Mass())
                        + " linear=" + std::to_string(linearVelocity.X) + "," + std::to_string(linearVelocity.Y) + "," + std::to_string(linearVelocity.Z)
                        + " angular=" + std::to_string(angularVelocity.X) + "," + std::to_string(angularVelocity.Y) + "," + std::to_string(angularVelocity.Z));
                } else if (BoxCollider3DComponent* boxCollider = dynamic_cast<BoxCollider3DComponent*>(component)) {
                    const float3 sizeValue = boxCollider->get_Size();
                    AppendRenderDiagnosticsLine(
                        "ProbeCube[" + std::to_string(probeCubeSlotIndex) + "] collider size="
                        + std::to_string(sizeValue.X) + "," + std::to_string(sizeValue.Y) + "," + std::to_string(sizeValue.Z)
                        + " layer=" + std::to_string(boxCollider->get_CollisionLayer())
                        + " mask=" + std::to_string(boxCollider->get_CollisionMask())
                        + " trigger=" + std::to_string(boxCollider->get_IsTrigger() ? 1 : 0));
                }
            }
#endif
        }

        ::float4x4 inverseTransposeNormalMatrix;
        float4x4::InverseTranspose__ref0_out1(world, inverseTransposeNormalMatrix);
        ::float4x4 uploadedNormalMatrix;
        float4x4::Transpose__ref0_out1(inverseTransposeNormalMatrix, uploadedNormalMatrix);

        ::float4x4 worldViewProjection;
        float4x4::Multiply__ref0_ref1_out2(world, CurrentViewProjection, worldViewProjection);

        if(TemporalMotionPass) {DrawTemporalMotion(drawable,model,worldViewProjection);return;}
        ::float4x4 transposedWorldViewProjection;
        float4x4::Transpose__ref0_out1(worldViewProjection, transposedWorldViewProjection);

        ::float4x4 transposedWorld;
        float4x4::Transpose__ref0_out1(world, transposedWorld);

        if (Logged3DVisitCount < MaxLogged3DVisitCount) {
            int rigidBodyKind = -1;
            List<Component*>* components = parent->get_Components();
#if HE_WINDOWS_HAS_RUNTIME_PHYSICS_DEBUG_TYPES
            for (int componentIndex = 0; componentIndex < components->Count(); componentIndex++) {
                if (RigidBody3DComponent* rigidBody = dynamic_cast<RigidBody3DComponent*>(components->get_Item(componentIndex))) {
                    rigidBodyKind = static_cast<int>(rigidBody->get_BodyKind());
                    break;
                }
            }
#endif

            std::string snapshotMaterialId = snapshotRootMaterial != nullptr ? snapshotRootMaterial->get_Id().raw() : std::string("<null>");
            AppendRenderSnapshotLine(
                "drawable[" + std::to_string(Logged3DVisitCount) + "] position=" + std::to_string(position.X.ToDouble()) + "," + std::to_string(position.Y.ToDouble()) + "," + std::to_string(position.Z.ToDouble()) +
                " scale=" + std::to_string(scale.X.ToDouble()) + "," + std::to_string(scale.Y.ToDouble()) + "," + std::to_string(scale.Z.ToDouble()) +
                " orientation=" + std::to_string(orientation.X.ToDouble()) + "," + std::to_string(orientation.Y.ToDouble()) + "," + std::to_string(orientation.Z.ToDouble()) + "," + std::to_string(orientation.W.ToDouble()) +
                " material=" + snapshotMaterialId +
                " rigidbody_kind=" + std::to_string(rigidBodyKind) +
                " vertices=" + std::to_string(model->VertexCount) +
                " indices=" + std::to_string(model->IndexCount));
            AppendRenderSnapshotLine(
                "drawable[" + std::to_string(Logged3DVisitCount) + "] world rows="
                "[" + std::to_string(world.M11.ToDouble()) + "," + std::to_string(world.M12.ToDouble()) + "," + std::to_string(world.M13.ToDouble()) + "," + std::to_string(world.M14.ToDouble()) + "]"
                "[" + std::to_string(world.M21.ToDouble()) + "," + std::to_string(world.M22.ToDouble()) + "," + std::to_string(world.M23.ToDouble()) + "," + std::to_string(world.M24.ToDouble()) + "]"
                "[" + std::to_string(world.M31.ToDouble()) + "," + std::to_string(world.M32.ToDouble()) + "," + std::to_string(world.M33.ToDouble()) + "," + std::to_string(world.M34.ToDouble()) + "]"
                "[" + std::to_string(world.M41.ToDouble()) + "," + std::to_string(world.M42.ToDouble()) + "," + std::to_string(world.M43.ToDouble()) + "," + std::to_string(world.M44.ToDouble()) + "]");
            AppendRenderSnapshotLine(
                "drawable[" + std::to_string(Logged3DVisitCount) + "] uploaded world rows="
                "[" + std::to_string(transposedWorld.M11.ToDouble()) + "," + std::to_string(transposedWorld.M12.ToDouble()) + "," + std::to_string(transposedWorld.M13.ToDouble()) + "," + std::to_string(transposedWorld.M14.ToDouble()) + "]"
                "[" + std::to_string(transposedWorld.M21.ToDouble()) + "," + std::to_string(transposedWorld.M22.ToDouble()) + "," + std::to_string(transposedWorld.M23.ToDouble()) + "," + std::to_string(transposedWorld.M24.ToDouble()) + "]"
                "[" + std::to_string(transposedWorld.M31.ToDouble()) + "," + std::to_string(transposedWorld.M32.ToDouble()) + "," + std::to_string(transposedWorld.M33.ToDouble()) + "," + std::to_string(transposedWorld.M34.ToDouble()) + "]"
                "[" + std::to_string(transposedWorld.M41.ToDouble()) + "," + std::to_string(transposedWorld.M42.ToDouble()) + "," + std::to_string(transposedWorld.M43.ToDouble()) + "," + std::to_string(transposedWorld.M44.ToDouble()) + "]");
            AppendRenderSnapshotLine(
                "drawable[" + std::to_string(Logged3DVisitCount) + "] wvp rows="
                "[" + std::to_string(worldViewProjection.M11.ToDouble()) + "," + std::to_string(worldViewProjection.M12.ToDouble()) + "," + std::to_string(worldViewProjection.M13.ToDouble()) + "," + std::to_string(worldViewProjection.M14.ToDouble()) + "]"
                "[" + std::to_string(worldViewProjection.M21.ToDouble()) + "," + std::to_string(worldViewProjection.M22.ToDouble()) + "," + std::to_string(worldViewProjection.M23.ToDouble()) + "," + std::to_string(worldViewProjection.M24.ToDouble()) + "]"
                "[" + std::to_string(worldViewProjection.M31.ToDouble()) + "," + std::to_string(worldViewProjection.M32.ToDouble()) + "," + std::to_string(worldViewProjection.M33.ToDouble()) + "," + std::to_string(worldViewProjection.M34.ToDouble()) + "]"
                "[" + std::to_string(worldViewProjection.M41.ToDouble()) + "," + std::to_string(worldViewProjection.M42.ToDouble()) + "," + std::to_string(worldViewProjection.M43.ToDouble()) + "," + std::to_string(worldViewProjection.M44.ToDouble()) + "]");
            Logged3DVisitCount++;
            if (Logged3DVisitCount >= MaxLogged3DVisitCount) {
                HasWrittenRenderSnapshot = true;
            }
        }

        try {
            int32_t submeshCount = ResolveRuntimeSubmeshCount(modelBase);
            const int32_t firstBatchSlot=SubmittedStaticBatch?SubmittedStaticBatch->Items.front().MaterialSlot:0;
            if(SubmittedStaticBatch)submeshCount=firstBatchSlot+1;
            for (int32_t submeshIndex = firstBatchSlot; submeshIndex < submeshCount; submeshIndex++) {
                RuntimeSubmesh* submesh = ResolveRuntimeSubmesh(modelBase, submeshIndex);
                RuntimeMaterial* runtimeMaterial = ResolveRuntimeMaterialForSubmesh(runtimeMaterials, submeshIndex);
                RuntimeMaterial* rootMaterial = runtimeMaterial != nullptr ? runtimeMaterial->ResolveRootMaterial() : nullptr;
                Win32ShaderResource* shaderResource = nullptr;
                if (rootMaterial != nullptr) {
                    std::string materialId = rootMaterial->get_Id().raw();
                    if (!materialId.empty()) {
                        auto materialResource = MaterialShaderResources.find(materialId);
                        if (materialResource != MaterialShaderResources.end()) {
                            shaderResource = materialResource->second.get();
                        }
                    }
                }

                Win32TransformConstants constants {};
                constants.World = StoreMatrix(transposedWorld);
                constants.WorldViewProjection = StoreMatrix(transposedWorldViewProjection);
                constants.WorldNormal = StoreMatrix(uploadedNormalMatrix);
                constants.CameraPosition = DirectX::XMFLOAT4(CurrentCameraPosition.X.ToSingle(), CurrentCameraPosition.Y.ToSingle(), CurrentCameraPosition.Z.ToSingle(), 0.0f);
                if(runtimeMaterial!=nullptr && runtimeMaterial->get_RenderState()==nullptr)
                    throw new InvalidOperationException("Runtime materials require render state before drawing.");
                constants.MaterialFlags = DirectX::XMFLOAT4(
                    runtimeMaterial != nullptr && runtimeMaterial->get_ReceivesShadows() ? 1.0f : 0.0f,
                    runtimeMaterial != nullptr && runtimeMaterial->get_SupportsEmissive() ? 1.0f : 0.0f,
                    runtimeMaterial != nullptr && runtimeMaterial->get_RenderState()->get_BlendMode()==MaterialBlendMode::AlphaBlend ? 1.0f : 0.0f,
                    runtimeMaterial != nullptr && runtimeMaterial->get_LightingModel()==RuntimeMaterialLightingModel::Unlit ? 1.0f : 0.0f);
                constants.LightDirection = DirectX::XMFLOAT4(-0.35f, -0.65f, -0.55f, 0.0f);
                constants.LightColor = DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
                constants.AmbientColor = DirectX::XMFLOAT4(0.16f, 0.18f, 0.22f, 1.0f);
                constants.SpecularColor = DirectX::XMFLOAT4(0.9f, 0.9f, 0.95f, 1.0f);
                constants.MaterialParameters = DirectX::XMFLOAT4(24.0f, 0.55f, 0.0f, 0.0f);

                if (rootMaterial != nullptr) {
                    if (shaderResource == nullptr) {
                        throw new InvalidOperationException("Standard materials require a packaged shader resource.");
                    }

                    visitStage = "apply_material";
                    ApplyMaterial(runtimeMaterial != nullptr ? runtimeMaterial : rootMaterial, ActiveToonPass == nullptr && !SsgiCaptureActive);
                    if(ActiveToonPass!=nullptr) {
                        // Reuse resolved inherited bindings from the material cache, matching the actual diffuse upload.
                        const auto& prepared=GetPreparedMaterial(RequireShaderRuntimeMaterial(runtimeMaterial != nullptr ? runtimeMaterial : rootMaterial));
                        for(const auto& binding:prepared.Textures) {
                            if(binding.DiffuseFallback && binding.Value!=nullptr && binding.Value->get_UsesRgbFontCoverage()) {
                                constants.MaterialFlags.w+=2.0f;
                                break;
                            }
                        }
                    }
                    // The paper/layer contracts own b1 and t1. Scene defaults may fill only registers
                    // that the material did not declare; applying lights/shadows unconditionally here
                    // replaces PaperAppearance and the live Overlay after their correct binding.
                    const auto& prepared=GetPreparedMaterial(RequireShaderRuntimeMaterial(runtimeMaterial != nullptr ? runtimeMaterial : rootMaterial));
                    prepared.BindUnclaimedSceneResources(context,ForwardLightConstantBuffer.Get(),
                        ShadowConstantBuffer.Get(),ShadowMapShaderResourceView.Get(),ShadowSamplerState.Get());
                } else {
                    visitStage = "bind_default_pipeline";
                    RenderManager2DBridge->BindOutputEncoding();
                    context->IASetInputLayout(InputLayout.Get());
                    context->VSSetShader(VertexShader.Get(), nullptr, 0);
                    context->PSSetShader(PixelShader.Get(), nullptr, 0);
                    ID3D11Buffer* transformBuffer = TransformBuffer.Get();
                    context->VSSetConstantBuffers(0, 1, &transformBuffer);
                    context->PSSetConstantBuffers(0, 1, &transformBuffer);
                }

                visitStage = "update_transform_buffer";
                {
                    HELENGINE_TRACY_DETAIL_GPU("Upload.Transform/bytes=" + std::to_string(sizeof(constants)));
                    context->UpdateSubresource(TransformBuffer.Get(), 0, nullptr, &constants, 0, 0);
                }

                if (ActiveToonPass != nullptr) {
                    if (rootMaterial == nullptr) {
                        throw std::logic_error("Camera toon geometry requires a packaged standard material.");
                    }
                    const bool inkGeometry=SceneInk && (InkCaptureActive || UsesSceneInkPass(ActiveToonPass));
                    if(InkCaptureActive) ActiveToonPass->BindCaptureGeometry(context,runtimeMaterial);
                    else ActiveToonPass->BindRegisteredGeometry(context,runtimeMaterial,inkGeometry,constants.MaterialFlags.z>0.5f,drawable);
                    if(inkGeometry) SceneInk->Bind(context,InkCaptureActive);
                }

                if(SsgiCaptureActive) {
                    if(rootMaterial==nullptr) throw std::logic_error("Shared SSGI capture requires authored standard material reflectance.");
                    SceneSsgi->BindCaptureGeometry(context);
                } else if(SceneSsgi && SsgiReceiverActive && ActiveToonPass!=nullptr) SceneSsgi->BindReceiver(context);

#ifdef HELENGINE_VOXEL_GI
                if(ActiveGiUsage) {
                    if(!rootMaterial) throw std::logic_error("Receiver usage requires the ordinary authored material alpha coverage.");
                    ActiveGiUsage->BindGeometry();
                }
#endif
                int32_t startElement = SubmittedStaticBatch ? 0 : ResolveRuntimeSubmeshStart(submesh);
                int32_t elementCount = SubmittedStaticBatch ? static_cast<int32_t>(SubmittedStaticBatch->IndexCount) : ResolveRuntimeSubmeshElementCount(submesh, model);
                if (elementCount <= 0) {
                    continue;
                }

#ifdef HELENGINE_VOXEL_GI
                if(ActiveToonPass!=nullptr) {
                    if(SceneGi) SceneGi->Bind(context);
                    else {
                        ID3D11Buffer* noGiBuffer=nullptr;ID3D11ShaderResourceView* noGiView=nullptr;
                        context->PSSetConstantBuffers(9,1,&noGiBuffer);context->PSSetShaderResources(17,1,&noGiView);
                    }
                }
#endif
                ApplyMaterialRasterizer(runtimeMaterial);
                if(!SsgiCaptureActive) ApplyMaterialOutput(runtimeMaterial);
#ifdef HELENGINE_LIGHTMAP
                const auto* lightmapDraw=SceneLightmap && ActiveToonPass && !IsShadowPassActive && !SsgiCaptureActive ? SceneLightmap->Bind(context,CurrentLightmapCamera,drawable,submeshIndex) : nullptr;
                if(lightmapDraw) {ActiveToonPass->BindLightmapGeometry(context,runtimeMaterial);context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);context->Draw(lightmapDraw->Count,0);++LastSurfaceDrawCalls;Win32SceneLightmap::Unbind(context);context->IASetVertexBuffers(0,1,&vertexBuffer,&stride,&offset);continue;}
#endif
                context->IASetPrimitiveTopology(ResolveDirectXTopology(submesh));
                if(SubmittedStaticBatch)ActiveToonPass->BindStaticBatchVertex(context);
                visitStage = model->IndexBuffer && model->IndexCount > 0 ? "draw_indexed" : "draw_vertices";
                {
                HELENGINE_TRACY_DETAIL_GPU("Submit/" + std::string(model->IndexBuffer && model->IndexCount > 0 ? "DrawIndexed" : "Draw")
                    + "/elements=" + std::to_string(elementCount) + "/submesh=" + std::to_string(submeshIndex)
                    + "/material=" + (rootMaterial ? rootMaterial->get_Id().raw() : std::string("default")));
                if (SubmittedStaticBatch || (model->IndexBuffer && model->IndexCount > 0)) {
                    context->DrawIndexed(static_cast<UINT>(elementCount), static_cast<UINT>(startElement), 0);
                } else {
                    context->Draw(static_cast<UINT>(elementCount), static_cast<UINT>(startElement));
                }
                ++LastSurfaceDrawCalls;
                }
#ifdef HELENGINE_VOXEL_GI
                if(ActiveToonPass!=nullptr) {
                    ID3D11Buffer* noGiBuffer=nullptr;ID3D11ShaderResourceView* noGiView=nullptr;
                    context->PSSetConstantBuffers(9,1,&noGiBuffer);context->PSSetShaderResources(17,1,&noGiView);
                }
#endif
            }
        } catch (const std::bad_alloc&) {
            std::string materialId = snapshotRootMaterial != nullptr ? snapshotRootMaterial->get_Id().raw() : std::string("<null>");
            std::string modelId = modelBase != nullptr ? modelBase->get_Id().raw() : std::string("<null>");
            RuntimeRenderDiagnostics::WriteHostEvent(
                "render-bad-alloc",
                "stage=" + std::string(visitStage)
                    + " entity_position=" + std::to_string(position.X.ToDouble()) + "," + std::to_string(position.Y.ToDouble()) + "," + std::to_string(position.Z.ToDouble())
                    + " material=" + materialId
                    + " model=" + modelId
                    + " shadow_pass=" + std::to_string(IsShadowPassActive ? 1 : 0));
            throw;
        }
    }

    /// Polls generic shader loading and creates fixed device state only after the complete 3D batch is ready.
    bool Win32RenderManager3D::EnsurePipelineState() {
        if(PipelineFailure) std::rethrow_exception(PipelineFailure);
        if(PipelinePrepared) return true;
        if(!ShaderCompilation) throw std::logic_error("Cannot prepare a disposed 3D renderer.");
        try {
            DirectX11ShaderCompilation::Bytecodes bytecodes;
            if(!ShaderCompilation->TryGetBytecodes(bytecodes)) return false;
            const auto& vertexShaderBlob=bytecodes[0];
            const auto& pixelShaderBlob=bytecodes[1];
            ThrowIfFailed(
                Bootstrap.GetDevice()->CreateVertexShader(vertexShaderBlob->GetBufferPointer(), vertexShaderBlob->GetBufferSize(), nullptr, VertexShader.GetAddressOf()),
                "ID3D11Device::CreateVertexShader failed for the Windows bridge.");
            ThrowIfFailed(
                Bootstrap.GetDevice()->CreatePixelShader(pixelShaderBlob->GetBufferPointer(), pixelShaderBlob->GetBufferSize(), nullptr, PixelShader.GetAddressOf()),
                "ID3D11Device::CreatePixelShader failed for the Windows bridge.");
            if (!HasWrittenRenderSnapshot) {
                AppendRenderSnapshotLine("pipeline shaders created");
            }

            static const D3D11_INPUT_ELEMENT_DESC InputElements[] = {
                { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 }
            };

            ThrowIfFailed(
                Bootstrap.GetDevice()->CreateInputLayout(
                    InputElements,
                    static_cast<UINT>(std::size(InputElements)),
                    vertexShaderBlob->GetBufferPointer(),
                    vertexShaderBlob->GetBufferSize(),
                    InputLayout.GetAddressOf()),
                "ID3D11Device::CreateInputLayout failed for the Windows bridge.");
            if (!HasWrittenRenderSnapshot) {
                AppendRenderSnapshotLine("input layout created");
            }

            D3D11_BUFFER_DESC constantBufferDescription {};
            constantBufferDescription.ByteWidth = sizeof(Win32TransformConstants);
            constantBufferDescription.Usage = D3D11_USAGE_DEFAULT;
            constantBufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

            ThrowIfFailed(
                Bootstrap.GetDevice()->CreateBuffer(&constantBufferDescription, nullptr, TransformBuffer.GetAddressOf()),
                "ID3D11Device::CreateBuffer failed for the Windows bridge transform buffer.");
            if (!HasWrittenRenderSnapshot) {
                AppendRenderSnapshotLine("transform buffer created");
            }

            EnsureTextureSamplerState();
            EnsureWhiteTextureFallbackResource();

            MaterialRasterizers.Initialize(Bootstrap.GetDevice());
            MaterialOutputs.Initialize(Bootstrap.GetDevice());

            D3D11_DEPTH_STENCIL_DESC depthStencilDescription {};
            depthStencilDescription.DepthEnable = TRUE;
            depthStencilDescription.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
            depthStencilDescription.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
            depthStencilDescription.StencilEnable = TRUE;
            depthStencilDescription.StencilReadMask = D3D11_DEFAULT_STENCIL_READ_MASK;
            depthStencilDescription.StencilWriteMask = D3D11_DEFAULT_STENCIL_WRITE_MASK;
            depthStencilDescription.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
            depthStencilDescription.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
            depthStencilDescription.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
            depthStencilDescription.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
            depthStencilDescription.BackFace = depthStencilDescription.FrontFace;

            ThrowIfFailed(
                Bootstrap.GetDevice()->CreateDepthStencilState(&depthStencilDescription, DepthStencilState.GetAddressOf()),
                "ID3D11Device::CreateDepthStencilState failed for the Windows bridge.");
            if (!HasWrittenRenderSnapshot) {
                AppendRenderSnapshotLine("depth stencil state created");
            }

            const auto& diagnosticVertexShaderBlob=bytecodes[2];
            const auto& diagnosticPixelShaderBlob=bytecodes[3];
            ThrowIfFailed(
                Bootstrap.GetDevice()->CreateVertexShader(diagnosticVertexShaderBlob->GetBufferPointer(), diagnosticVertexShaderBlob->GetBufferSize(), nullptr, DiagnosticVertexShader.GetAddressOf()),
                "ID3D11Device::CreateVertexShader failed for the Windows bridge diagnostic pass.");
            ThrowIfFailed(
                Bootstrap.GetDevice()->CreatePixelShader(diagnosticPixelShaderBlob->GetBufferPointer(), diagnosticPixelShaderBlob->GetBufferSize(), nullptr, DiagnosticPixelShader.GetAddressOf()),
                "ID3D11Device::CreatePixelShader failed for the Windows bridge diagnostic pass.");

            static const D3D11_INPUT_ELEMENT_DESC DiagnosticInputElements[] = {
                { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }
            };

            ThrowIfFailed(
                Bootstrap.GetDevice()->CreateInputLayout(
                    DiagnosticInputElements,
                    static_cast<UINT>(std::size(DiagnosticInputElements)),
                    diagnosticVertexShaderBlob->GetBufferPointer(),
                    diagnosticVertexShaderBlob->GetBufferSize(),
                    DiagnosticInputLayout.GetAddressOf()),
                "ID3D11Device::CreateInputLayout failed for the Windows bridge diagnostic pass.");
            if (!HasWrittenRenderSnapshot) {
                AppendRenderSnapshotLine("diagnostic pipeline created");
            }

            InitializeShadowPipelineState(bytecodes);
            PipelinePrepared=true;
            ShaderCompilation.reset();
            return true;
        } catch(...) { PipelineFailure=std::current_exception(); throw; }
    }

    /// Creates shadow resources from completed bytecode on the render thread without invoking the compiler.
    void Win32RenderManager3D::InitializeShadowPipelineState(const DirectX11ShaderCompilation::Bytecodes& bytecodes) {
        const auto& vertexShaderBlob=bytecodes[4];
        const auto& pixelShaderBlob=bytecodes[5];
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateVertexShader(vertexShaderBlob->GetBufferPointer(), vertexShaderBlob->GetBufferSize(), nullptr, ShadowVertexShader.GetAddressOf()),
            "ID3D11Device::CreateVertexShader failed for the Windows bridge shadow pass.");
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreatePixelShader(pixelShaderBlob->GetBufferPointer(), pixelShaderBlob->GetBufferSize(), nullptr, ShadowPixelShader.GetAddressOf()),
            "ID3D11Device::CreatePixelShader failed for the Windows bridge shadow pass.");

        static const D3D11_INPUT_ELEMENT_DESC ShadowInputElements[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }
        };

        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateInputLayout(
                ShadowInputElements,
                static_cast<UINT>(std::size(ShadowInputElements)),
                vertexShaderBlob->GetBufferPointer(),
                vertexShaderBlob->GetBufferSize(),
                ShadowInputLayout.GetAddressOf()),
            "ID3D11Device::CreateInputLayout failed for the Windows bridge shadow pass.");

        D3D11_BUFFER_DESC forwardLightBufferDescription {};
        forwardLightBufferDescription.ByteWidth = sizeof(Win32ForwardLightConstants);
        forwardLightBufferDescription.Usage = D3D11_USAGE_DEFAULT;
        forwardLightBufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateBuffer(&forwardLightBufferDescription, nullptr, ForwardLightConstantBuffer.GetAddressOf()),
            "ID3D11Device::CreateBuffer failed for the Windows bridge forward-light constant buffer.");

        D3D11_BUFFER_DESC shadowBufferDescription {};
        shadowBufferDescription.ByteWidth = sizeof(Win32ShadowConstants);
        shadowBufferDescription.Usage = D3D11_USAGE_DEFAULT;
        shadowBufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateBuffer(&shadowBufferDescription, nullptr, ShadowConstantBuffer.GetAddressOf()),
            "ID3D11Device::CreateBuffer failed for the Windows bridge shadow constant buffer.");

        D3D11_BUFFER_DESC shadowTransformBufferDescription {};
        shadowTransformBufferDescription.ByteWidth = sizeof(Win32ShadowTransformConstants);
        shadowTransformBufferDescription.Usage = D3D11_USAGE_DEFAULT;
        shadowTransformBufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateBuffer(&shadowTransformBufferDescription, nullptr, ShadowTransformBuffer.GetAddressOf()),
            "ID3D11Device::CreateBuffer failed for the Windows bridge shadow transform buffer.");

        ResizeDirectionalShadowMap(DirectionalShadowMapResolution,SceneInk?1024:DirectionalShadowMapResolution);

        D3D11_SAMPLER_DESC shadowSamplerDescription {};
        shadowSamplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        shadowSamplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        shadowSamplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        shadowSamplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        shadowSamplerDescription.MinLOD = 0;
        shadowSamplerDescription.MaxLOD = D3D11_FLOAT32_MAX;
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateSamplerState(&shadowSamplerDescription, ShadowSamplerState.GetAddressOf()),
            "ID3D11Device::CreateSamplerState failed for the Windows bridge shadow sampler.");

        auto shadowRasterizerDescription=Win32ShadowRasterizerState::Describe(false);
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateRasterizerState(&shadowRasterizerDescription, ShadowRasterizerState.GetAddressOf()),
            "ID3D11Device::CreateRasterizerState failed for the Windows bridge shadow rasterizer state.");
        shadowRasterizerDescription=Win32ShadowRasterizerState::Describe(true);
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateRasterizerState(&shadowRasterizerDescription,InkShadowRasterizerState.GetAddressOf()),
            "ID3D11Device::CreateRasterizerState failed for the Windows bridge hard ink shadow rasterizer state.");

        D3D11_DEPTH_STENCIL_DESC shadowDepthStencilDescription {};
        shadowDepthStencilDescription.DepthEnable = TRUE;
        shadowDepthStencilDescription.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        shadowDepthStencilDescription.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateDepthStencilState(&shadowDepthStencilDescription, ShadowDepthStencilState.GetAddressOf()),
            "ID3D11Device::CreateDepthStencilState failed for the Windows bridge shadow depth state.");
    }

    /// <summary>Creates all replacement depth views before replacing the last complete shadow allocation.</summary>
    void Win32RenderManager3D::ResizeDirectionalShadowMap(UINT edge,UINT height) {
        if(ShadowMapTexture && ShadowMapEdge==edge && ShadowMapHeight==height) return;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        D3D11_TEXTURE2D_DESC shadowTextureDescription {};
        shadowTextureDescription.Width = edge;
        shadowTextureDescription.Height = height;
        shadowTextureDescription.MipLevels = 1;
        shadowTextureDescription.ArraySize = 1;
        shadowTextureDescription.Format = DXGI_FORMAT_R32_TYPELESS;
        shadowTextureDescription.SampleDesc.Count = 1;
        shadowTextureDescription.Usage = D3D11_USAGE_DEFAULT;
        shadowTextureDescription.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateTexture2D(&shadowTextureDescription, nullptr, texture.GetAddressOf()),
            "ID3D11Device::CreateTexture2D failed for the Windows bridge shadow map.");

        D3D11_DEPTH_STENCIL_VIEW_DESC shadowDepthStencilViewDescription {};
        shadowDepthStencilViewDescription.Format = DXGI_FORMAT_D32_FLOAT;
        shadowDepthStencilViewDescription.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateDepthStencilView(texture.Get(), &shadowDepthStencilViewDescription, depth.GetAddressOf()),
            "ID3D11Device::CreateDepthStencilView failed for the Windows bridge shadow depth buffer.");

        D3D11_SHADER_RESOURCE_VIEW_DESC shadowShaderResourceViewDescription {};
        shadowShaderResourceViewDescription.Format = DXGI_FORMAT_R32_FLOAT;
        shadowShaderResourceViewDescription.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        shadowShaderResourceViewDescription.Texture2D.MipLevels = 1;
        shadowShaderResourceViewDescription.Texture2D.MostDetailedMip = 0;
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateShaderResourceView(texture.Get(), &shadowShaderResourceViewDescription, view.GetAddressOf()),
            "ID3D11Device::CreateShaderResourceView failed for the Windows bridge shadow map.");

        ID3D11ShaderResourceView* empty=nullptr;Bootstrap.GetDeviceContext()->PSSetShaderResources(1,1,&empty);
        ShadowMapTexture=std::move(texture);ShadowMapDepthStencilView=std::move(depth);ShadowMapShaderResourceView=std::move(view);ShadowMapEdge=edge;ShadowMapHeight=height;LastInkShadowSeconds=-1;
    }

    /// Creates the default sampler used by material texture bindings.
    void Win32RenderManager3D::EnsureTextureSamplerState() {
        if (TextureSamplerState) {
            return;
        }

        D3D11_SAMPLER_DESC samplerDescription {};
        samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
        samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
        samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        samplerDescription.ComparisonFunc = D3D11_COMPARISON_NEVER;
        samplerDescription.MinLOD = 0.0f;
        samplerDescription.MaxLOD = D3D11_FLOAT32_MAX;

        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateSamplerState(&samplerDescription, TextureSamplerState.GetAddressOf()),
            "ID3D11Device::CreateSamplerState failed for the Windows bridge texture sampler.");
    }

    /// Creates the opaque-white fallback texture used when one standard material omits an authored diffuse texture.
    void Win32RenderManager3D::EnsureWhiteTextureFallbackResource() {
        if (WhiteTextureFallback && WhiteTextureFallbackShaderResourceView) {
            return;
        }

        const uint32_t whitePixel = 0xFFFFFFFFu;
        D3D11_TEXTURE2D_DESC whiteTextureDescription {};
        whiteTextureDescription.Width = 1;
        whiteTextureDescription.Height = 1;
        whiteTextureDescription.MipLevels = 1;
        whiteTextureDescription.ArraySize = 1;
        whiteTextureDescription.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        whiteTextureDescription.SampleDesc.Count = 1;
        whiteTextureDescription.Usage = D3D11_USAGE_DEFAULT;
        whiteTextureDescription.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA whiteTextureData {};
        whiteTextureData.pSysMem = &whitePixel;
        whiteTextureData.SysMemPitch = sizeof(uint32_t);

        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateTexture2D(&whiteTextureDescription, &whiteTextureData, WhiteTextureFallback.GetAddressOf()),
            "ID3D11Device::CreateTexture2D failed for the Windows bridge white fallback texture.");

        D3D11_SHADER_RESOURCE_VIEW_DESC whiteResourceViewDescription {};
        whiteResourceViewDescription.Format = whiteTextureDescription.Format;
        whiteResourceViewDescription.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        whiteResourceViewDescription.Texture2D.MostDetailedMip = 0;
        whiteResourceViewDescription.Texture2D.MipLevels = 1;

        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateShaderResourceView(WhiteTextureFallback.Get(), &whiteResourceViewDescription, WhiteTextureFallbackShaderResourceView.GetAddressOf()),
            "ID3D11Device::CreateShaderResourceView failed for the Windows bridge white fallback texture.");
    }

    /// Creates the small diagnostic triangle buffer used to prove the native pipeline can draw to the back buffer.
    void Win32RenderManager3D::EnsureDebugTriangleBuffer() {
        if (DebugTriangleBuffer) {
            return;
        }

        const Win32VertexPositionNormalUV vertices[] = {
            { DirectX::XMFLOAT3(-1.0f, -1.0f, 0.0f), DirectX::XMFLOAT3(0.0f, 0.0f, -1.0f), DirectX::XMFLOAT2(0.0f, 0.0f) },
            { DirectX::XMFLOAT3(-1.0f, 3.0f, 0.0f), DirectX::XMFLOAT3(0.0f, 0.0f, -1.0f), DirectX::XMFLOAT2(0.0f, 1.0f) },
            { DirectX::XMFLOAT3(3.0f, -1.0f, 0.0f), DirectX::XMFLOAT3(0.0f, 0.0f, -1.0f), DirectX::XMFLOAT2(1.0f, 0.0f) }
        };

        D3D11_BUFFER_DESC vertexBufferDescription {};
        vertexBufferDescription.ByteWidth = static_cast<UINT>(sizeof(vertices));
        vertexBufferDescription.Usage = D3D11_USAGE_DEFAULT;
        vertexBufferDescription.BindFlags = D3D11_BIND_VERTEX_BUFFER;

        D3D11_SUBRESOURCE_DATA vertexData {};
        vertexData.pSysMem = vertices;

        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateBuffer(&vertexBufferDescription, &vertexData, DebugTriangleBuffer.GetAddressOf()),
            "ID3D11Device::CreateBuffer failed for the Windows bridge debug triangle.");
    }

    /// Registers one live camera without changing engine-core or other platform contracts.
    /// Registers only the isolated camera's final output rectangle, leaving shared scene outputs untouched.
    void Win32RenderManager3D::ConfigureCameraOutputCrop(ICamera* camera, ICamera* source, const D3D11_RECT& rectangle) {
        if(!camera || !source || camera==source) throw std::invalid_argument("Camera crop requires distinct live cameras.");
        auto origin=CameraToonPasses.find(source);
        if(origin==CameraToonPasses.end()) throw std::logic_error("Camera crop requires an initialized source presentation pass.");
        if(CameraToonPasses.find(camera)==CameraToonPasses.end()) ConfigureCameraToon(camera,true,0,0,4);
        CameraToonPasses.at(camera)->ConfigureOutputCrop(*CameraToonPasses.at(source),rectangle);
        CameraCropSources[camera]=source;
    }

    bool Win32RenderManager3D::UsesSceneInk(ICamera* camera) const {
        auto crop=CameraCropSources.find(camera);
        if(crop!=CameraCropSources.end()) camera=crop->second;
        return SceneInk && (camera==InkFirstCamera || camera==InkSecondCamera);
    }

    bool Win32RenderManager3D::UsesSceneInkPass(const Win32CameraToonPass* pass) const {
        if(!SceneInk || !pass) return false;
        for(const auto& entry:CameraToonPasses) {
            if(entry.second.get()==pass) return UsesSceneInk(entry.first);
        }
        return false;
    }

    void Win32RenderManager3D::ConfigureCameraDepthOccluder(ICamera* camera, ICamera* occluder) {
        if(!camera || !occluder || camera==occluder) throw std::invalid_argument("Depth occlusion requires distinct live cameras.");
        if(!DepthOccluderBlend) {
            D3D11_BLEND_DESC description{};
            auto& target=description.RenderTarget[0];
            target.SrcBlend=D3D11_BLEND_ONE; target.DestBlend=D3D11_BLEND_ZERO; target.BlendOp=D3D11_BLEND_OP_ADD;
            target.SrcBlendAlpha=D3D11_BLEND_ONE; target.DestBlendAlpha=D3D11_BLEND_ZERO; target.BlendOpAlpha=D3D11_BLEND_OP_ADD;
            // Independent blending is disabled: target zero's zero write mask applies to every MRT.
            ThrowIfFailed(Bootstrap.GetDevice()->CreateBlendState(&description,DepthOccluderBlend.GetAddressOf()),"Create depth-only camera blend state");
        }
        CameraDepthOccluders[camera]=occluder;
    }

    void Win32RenderManager3D::RenderCameraDepthOccluder(ICamera* camera) {
        HELENGINE_TRACY_DETAIL_GPU("Camera.DepthOccluder");
        auto found=CameraDepthOccluders.find(camera);
        if(found==CameraDepthOccluders.end()) return;
        auto* queue=found->second->get_RenderQueue3D();
        if(!queue) return;
        DepthOccluderActive=true;
        try {
            if(auto* ordered=dynamic_cast<RenderList3D*>(queue)) ordered->VisitCameraOrdered(this,found->second);
            else queue->VisitOrdered(this);
        } catch(...) { DepthOccluderActive=false; throw; }
        DepthOccluderActive=false;
    }

    void Win32RenderManager3D::ConfigureCameraToon(ICamera* camera, bool enabled, float outsidePixels, float insidePixels, int bands) {
        if (camera == nullptr || camera->get_Parent() == nullptr) {
            throw std::invalid_argument("Camera toon requires a live camera with an owning entity.");
        }
        if (!enabled) {
            ClearCameraToon(camera);
            return;
        }
        auto existing = CameraToonPasses.find(camera);
        if (existing != CameraToonPasses.end()) {
            existing->second->Configure(outsidePixels, insidePixels, bands);
        } else {
            auto pass = std::make_unique<Win32CameraToonPass>(Bootstrap.GetDevice(), outsidePixels, insidePixels, bands);
            CameraToonPasses.emplace(camera, std::move(pass));
        }
    }

    void Win32RenderManager3D::ConfigureCameraSelection(ICamera* camera,int rgb,float radius,float left,float top,float right,float bottom) {
        ConfigureCameraToon(camera,true,0,0,3);
        CameraToonPasses.at(camera)->ConfigureSelection(((rgb>>16)&255)/255.0f,((rgb>>8)&255)/255.0f,(rgb&255)/255.0f,radius,left,top,right,bottom);
    }

    /// Requires existing camera registration so optional effects never invent outline settings.
    void Win32RenderManager3D::ConfigureCameraToonEffects(ICamera* camera, const CameraToonEffectsConfiguration& configuration) {
        auto found=CameraToonPasses.find(camera);
        if(found==CameraToonPasses.end()) throw std::invalid_argument("Camera effects require prior ConfigureCameraToon registration.");
        found->second->ConfigureEffects(configuration);
    }

    /// Borrows the exact material instance submitted by the camera's drawable.
    /// Updates a resin lamp only after its camera and material have been registered.
    void Win32RenderManager3D::ConfigureCameraResinLamp(ICamera* camera, RuntimeMaterial* material, float x, float y, float brightness, float aspect) {
        auto found=CameraToonPasses.find(camera);
        if(found==CameraToonPasses.end()) throw std::invalid_argument("Resin lamps require a registered camera.");
        found->second->ConfigureResinLamp(material,x,y,brightness,aspect);
    }
    void Win32RenderManager3D::ConfigureCameraToonMaterialEffects(ICamera* camera, RuntimeMaterial* material, float reflectivity, float bloomWeight, bool pearlSurface, bool toonSurface, float outlineScale, float metallic, bool outlineOnly, float resinStrength) {
        auto found=CameraToonPasses.find(camera);
        if(found==CameraToonPasses.end()) throw std::invalid_argument("Camera material effects require prior ConfigureCameraToon registration.");
        found->second->ConfigureMaterialEffects(material,reflectivity,bloomWeight,pearlSurface,toonSurface,outlineScale,metallic,outlineOnly,resinStrength);
    }

    /// Performs the explicitly requested environment upload on the renderer's immediate context.
    void Win32RenderManager3D::SetCameraToonEnvironment(ICamera* camera, uint32_t width, uint32_t height, const uint8_t* rgbaBytes, std::size_t byteCount) {
        auto found=CameraToonPasses.find(camera);
        if(found==CameraToonPasses.end()) throw std::invalid_argument("Camera environment requires prior ConfigureCameraToon registration.");
        found->second->SetEnvironment(Bootstrap.GetDeviceContext(),width,height,rgbaBytes,byteCount);
    }

    /// Explicitly pairs queues without changing visibility or borrowing any foreign scene objects.
    void Win32RenderManager3D::ConfigureCameraShadowPeer(ICamera* camera, ICamera* peer) {
        if (camera == nullptr || peer == nullptr || camera == peer) throw std::invalid_argument("Shadow sharing requires two distinct cameras.");
        CameraShadowPeers[camera] = peer;
    }

    /// <summary>Passes validated Windows-only settings to the shared device owner.</summary>
    void Win32RenderManager3D::ConfigureDlss(int mode,bool dynamicResolution,double gpuBudgetMilliseconds) {
        const int previousMode=Bootstrap.GetDlssMode();
        Bootstrap.ConfigureDlss(mode,dynamicResolution,gpuBudgetMilliseconds);
        AppendRenderDiagnosticsLine("dlss.configured mode="+std::to_string(mode)+" dynamic="+std::to_string(dynamicResolution)
            +" budget_ms="+std::to_string(gpuBudgetMilliseconds)+" available="+std::to_string(Bootstrap.GetDlss().IsAvailable())
            +" reason="+Bootstrap.GetDlss().GetUnavailableReason());
        if(previousMode!=Bootstrap.GetDlssMode()) {DlssEvaluated=false;for(auto& camera:CameraTemporalPasses) camera.second->Invalidate();}
    }
    /// <summary>Creates independent temporal camera state without affecting unregistered cameras.</summary>
    void Win32RenderManager3D::ConfigureCameraDlss(ICamera* camera,bool enabled) {
        if(!camera) throw std::invalid_argument("DLSS camera registration requires a camera.");
        if(enabled) {
            if(CameraTemporalPasses.contains(camera)) return;
            if(!NextTemporalViewportId) throw std::overflow_error("DLSS viewport identities exhausted.");
            CameraTemporalIds.emplace(camera,NextTemporalViewportId++);
            CameraTemporalPasses.emplace(camera,std::make_unique<Win32CameraTemporalPass>(Bootstrap.GetDevice()));
        } else {
            const auto id=CameraTemporalIds.find(camera);
            if(id!=CameraTemporalIds.end()) {Bootstrap.GetDlss().ReleaseViewport(id->second);Bootstrap.RemoveDlssScaleBounds(id->second);CameraTemporalIds.erase(id);}
            StaticQueues.erase(camera);
        CameraTemporalPasses.erase(camera);
        }
    }
    /// <summary>Registers borrowed subtree roots; callers remove them before destroying their scene entities.</summary>
    void Win32RenderManager3D::ConfigureNativeResolutionEntity(Entity* entity,bool enabled) {
        if(!entity) throw std::invalid_argument("Native-resolution registration requires an entity.");
        if(enabled) NativeResolutionEntities.insert(entity);else NativeResolutionEntities.erase(entity);
    }
    /// <summary>Separates actual SDK execution from hardware availability and asynchronous shader preparation.</summary>
    double Win32RenderManager3D::GetGpuRenderMilliseconds() const {return Bootstrap.GetGpuRenderMilliseconds();}

    ::int4 Win32RenderManager3D::GetSceneRenderResolution() const { return SceneRenderResolution; }

    int Win32RenderManager3D::GetDlssStatus() const {
        if(Bootstrap.GetDlssMode()==0) return 0;
        if(!Bootstrap.GetDlss().IsAvailable()) return 2;
        return DlssEvaluated?1:3;
    }
    /// <summary>Preserves all text meshes and explicitly opted-in icon geometry as native 3D content.</summary>
    bool Win32RenderManager3D::IsNativeResolutionDrawable(IDrawable3D* drawable) const {
#if __has_include("TextMeshComponent.hpp")
        if(dynamic_cast<TextMeshComponent*>(drawable)) return true;
#endif
        for(Entity* entity=drawable->get_Parent();entity;entity=entity->get_Parent()) if(NativeResolutionEntities.contains(entity)) return true;
        return false;
    }
    /// <summary>Uses actual prior GPU vertex positions for rigid and animated motion with the same submesh topology and alpha.</summary>
    void Win32RenderManager3D::DrawTemporalMotion(IDrawable3D* drawable,Win32RuntimeModel* model,const ::float4x4& worldViewProjection) {
        auto* context=Bootstrap.GetDeviceContext();auto* materials=drawable->get_Materials();const auto clip=StoreMatrix(worldViewProjection);
        const int first=SubmittedStaticBatch?SubmittedStaticBatch->Items.front().MaterialSlot:0;
        const int count=SubmittedStaticBatch?first+1:ResolveRuntimeSubmeshCount(model);bool submitted=false;
        const void* motionIdentity=SubmittedStaticBatch?static_cast<const void*>(SubmittedStaticBatch):drawable;
        ID3D11Buffer* motionVertices=SubmittedStaticBatch?SubmittedStaticBatch->Vertices.Get():model->VertexBuffer.Get();
        for(int index=first;index<count;++index) {
            auto* material=ResolveRuntimeMaterialForSubmesh(materials,index);
            if(ActiveToonPass && ActiveToonPass->WritesAuxiliaryContours(material)) continue;
            if(material) {ApplyMaterial(material, false);ApplyMaterialRasterizer(material);}
            auto* submesh=ResolveRuntimeSubmesh(model,index);
            const int32_t startElement=SubmittedStaticBatch?0:ResolveRuntimeSubmeshStart(submesh);
            const int32_t elementCount=SubmittedStaticBatch?static_cast<int32_t>(SubmittedStaticBatch->IndexCount):ResolveRuntimeSubmeshElementCount(submesh,model);
            ActiveTemporalPass->BindObject(context,motionIdentity,motionVertices,clip,SubmittedStaticBatch?sizeof(DirectX11StaticMeshBatch::Vertex):32);submitted=true;
            context->IASetPrimitiveTopology(ResolveDirectXTopology(submesh));
            if(SubmittedStaticBatch || (model->IndexBuffer && model->IndexCount>0)) context->DrawIndexed(static_cast<UINT>(elementCount),static_cast<UINT>(startElement),0);
            else context->Draw(static_cast<UINT>(elementCount),static_cast<UINT>(startElement));
        }
        // An outline-only proxy has no visible surface and therefore no temporal ownership.
        if(submitted) ActiveTemporalPass->EndObject(context,motionIdentity,motionVertices,clip);
    }

    /// Removes exact camera identity without dereferencing a camera during entity teardown.
    void Win32RenderManager3D::ClearCameraToon(ICamera* camera) {
        CameraDepthOccluders.erase(camera);
        for(auto entry=CameraDepthOccluders.begin();entry!=CameraDepthOccluders.end();) {
            if(entry->second==camera) entry=CameraDepthOccluders.erase(entry); else ++entry;
        }
        CameraCropSources.erase(camera);
        for(auto entry=CameraCropSources.begin();entry!=CameraCropSources.end();) {
            if(entry->second==camera) entry=CameraCropSources.erase(entry); else ++entry;
        }
        if (camera == nullptr) throw std::invalid_argument("Camera toon removal requires a camera identity.");
        auto temporalId=CameraTemporalIds.find(camera);
        if(temporalId!=CameraTemporalIds.end()) {Bootstrap.GetDlss().ReleaseViewport(temporalId->second);Bootstrap.RemoveDlssScaleBounds(temporalId->second);CameraTemporalIds.erase(temporalId);}
        StaticQueues.erase(camera);
        CameraTemporalPasses.erase(camera);
        CameraShadowPeers.erase(camera);
        for (auto entry = CameraShadowPeers.begin(); entry != CameraShadowPeers.end();) {
            if (entry->second == camera) entry = CameraShadowPeers.erase(entry);
            else ++entry;
        }
        auto existing = CameraToonPasses.find(camera);
        if (existing != CameraToonPasses.end()) {
            if (ActiveToonPass == existing->second.get()) throw std::logic_error("Cannot remove camera toon settings during its active geometry pass.");
            CameraToonPasses.erase(existing);
        }
    }

    /// Clears the selected camera and finishes its optional toon composition before any 2D draw.
    /// Retires registry ownership before a camera can be destroyed or reused at the same address.
    void Win32RenderManager3D::ReleaseCameraColorCache(ICamera* camera) {
        ComposedFrame.Invalidate();
        auto found=ColorLayerTargets.find(camera);
        if (found!=ColorLayerTargets.end()) {
            auto* target=found->second;
            ColorLayerBytes-=uint64_t(target->get_Width())*target->get_Height()*(ColorCacheHdr?12:8);
            RenderManager2DBridge->ReleaseTexture(target);
            ColorLayerTargets.erase(found);
        }
        ColorLayerRevisions.erase(camera);
    }

    /// Resolves the current renderable output only for the duration of a same-format GPU copy.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> Win32RenderManager3D::GetCompositionOutput() {
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;
        OutputBootstrap->GetRenderTargetView()->GetResource(&resource);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        const HRESULT result = resource.As(&texture);
        if (FAILED(result)) throw std::runtime_error("Final composition output is not a 2D texture.");
        return texture;
    }

    /// Accepts explicitly invalidated layers plus empty passes; direct content and asynchronous/effect passes must render normally.
    bool Win32RenderManager3D::BuildCompositionKey(List<ICamera*>* cameras, std::vector<uint64_t>& key) {
        key.clear();
        if (OutputBootstrap != &Bootstrap || OutputBootstrap->GetSampleCount() != 1
            || !PipelinePrepared || !RenderManager2DBridge->IsPipelineReady() || SceneSsgi || SceneInk) return false;
#ifdef HELENGINE_VOXEL_GI
        if (SceneGi) return false;
#endif
#ifdef HELENGINE_LIGHTMAP
        if (SceneLightmap) return false;
#endif
        key.push_back(OutputBootstrap->GetWidth()); key.push_back(OutputBootstrap->GetHeight());
        key.push_back(OutputBootstrap->IsHdrOutput());
        key.push_back(std::bit_cast<uint32_t>(OutputBootstrap->GetSdrWhiteScale()));
        key.push_back(static_cast<uint64_t>(AlphaMode)); key.push_back(static_cast<uint64_t>(OverlayBackground));
        int retainedPasses = 0;
        for (int32_t index = 0; index < cameras->Count(); ++index) {
            auto* camera = (*cameras)[index];
            if (!camera || !camera->get_Parent() || !camera->get_Parent()->get_IsHierarchyEnabled()) continue;
            if (camera->get_RenderTarget()) return false;
            if (!IsCameraVisibleInWindow(camera, get_RenderWindowHandle())) continue;
            if (CameraToonPasses.count(camera) || CameraTemporalPasses.count(camera)
                || CameraCropSources.count(camera) || CameraDepthOccluders.count(camera)) return false;
            auto* settings = camera->get_RenderSettings();
            auto* queue2D = camera->get_RenderQueue2D();
            const int count2D = queue2D ? queue2D->get_Count() : 0;
            const int count3D = camera->get_RenderQueue3D()->get_Count();
            auto* environment = camera->get_Parent()->get_OwnerCore()->get_UiEnvironment();
            const int64_t environmentRevision = environment ? environment->get_Revision() : 0;
            const bool retained = settings && settings->get_CacheIsolatedColorLayer();
            key.push_back(reinterpret_cast<uintptr_t>(camera));
            key.push_back(camera->get_LayerMask()); key.push_back(camera->get_CameraDrawOrder());
            key.push_back(count2D); key.push_back(count3D); key.push_back(environmentRevision);
            key.push_back(retained ? 1 : 0);
            if (retained) {
                if (settings->get_AutomaticUiInvalidation() ? count3D != 0 : !camera->get_ClearSettings().get_ClearDepthEnabled()) return false;
                // A pass that does not fit an individual image can still publish its completed direct draw.
                // Readiness and exact pre/post keys guard the complete frame; no partial layer is promoted.
                key.push_back(static_cast<uint64_t>(settings->get_ColorLayerRevision()));
                key.push_back(settings->get_AutomaticUiInvalidation() ? 1 : 0);
                ++retainedPasses;
            } else if (count2D || count3D) return false;
            // Empty passes can still clear color/depth. Their ordered identity and every clear parameter matter.
            auto clear = camera->get_ClearSettings();
            auto color = clear.get_ClearColor();
            key.push_back(clear.get_ClearColorEnabled());
            key.push_back(std::bit_cast<uint32_t>(color.X.ToSingle())); key.push_back(std::bit_cast<uint32_t>(color.Y.ToSingle()));
            key.push_back(std::bit_cast<uint32_t>(color.Z.ToSingle())); key.push_back(std::bit_cast<uint32_t>(color.W.ToSingle()));
            key.push_back(clear.get_ClearDepthEnabled()); key.push_back(std::bit_cast<uint32_t>(clear.get_ClearDepth()));
            key.push_back(clear.get_ClearStencilEnabled()); key.push_back(clear.get_ClearStencil());
            const auto viewport = ResolveViewport(camera);
            key.push_back(std::bit_cast<uint32_t>(viewport.TopLeftX)); key.push_back(std::bit_cast<uint32_t>(viewport.TopLeftY));
            key.push_back(std::bit_cast<uint32_t>(viewport.Width)); key.push_back(std::bit_cast<uint32_t>(viewport.Height));
            key.push_back(std::bit_cast<uint32_t>(viewport.MinDepth)); key.push_back(std::bit_cast<uint32_t>(viewport.MaxDepth));
        }
        return retainedPasses > 0;
    }

    /// Retains explicit independent SDR/HDR, single-sample passes; unsupported output modes stay lossless and direct.
    bool Win32RenderManager3D::RenderCachedColorLayer(ICamera* camera, bool firstCamera) {
#if !__has_include("RenderCommandListBuilder2D.hpp")
        // The legacy immediate text path may use destination-dependent RGB coverage.
        // Retention is supported only by the alpha-coverage command pipeline.
        return false;
#endif
        auto* settings=camera->get_RenderSettings();
        if (!settings || !settings->get_CacheIsolatedColorLayer() || OutputBootstrap!=&Bootstrap
            || OutputBootstrap->GetSampleCount()!=1
            || (settings->get_AutomaticUiInvalidation() ? camera->get_RenderQueue3D()->get_Count()!=0
                : !camera->get_ClearSettings().get_ClearDepthEnabled())
            || CameraToonPasses.count(camera) || CameraTemporalPasses.count(camera)
            || SceneSsgi || !PipelinePrepared || !RenderManager2DBridge->IsPipelineReady()) {
            ReleaseCameraColorCache(camera);return false;
        }
        const int width=OutputBootstrap->GetWidth(),height=OutputBootstrap->GetHeight();
        if(width<=0 || height<=0) return false;
        auto found=ColorLayerTargets.find(camera);
        if(found!=ColorLayerTargets.end() && (found->second->get_Width()!=width || found->second->get_Height()!=height)) {
            ReleaseCameraColorCache(camera);found=ColorLayerTargets.end();
        }
        if(found==ColorLayerTargets.end()) {
            const uint64_t bytes=uint64_t(width)*height*(ColorCacheHdr?12:8);
            const uint64_t available=64ull*1024*1024-CompositionReserveBytes;
            if(bytes>available || ColorLayerBytes>available-bytes) return false;
            auto* target=RenderManager2DBridge->CreateCameraTarget(width,height,false,ColorCacheHdr);
            ColorLayerTargets.emplace(camera,target);ColorLayerBytes+=bytes;
            found=ColorLayerTargets.find(camera);
        }
        auto* target=found->second;
        auto* environment=camera->get_Parent()->get_OwnerCore()->get_UiEnvironment();
        // CacheIsolatedColorLayer requires the owner to advance ColorLayerRevision for every visual change.
        // Automatic UI invalidation supplies the same contract for built-in components, including membership
        // and transforms. Reading queue Version here sorts every drawable on a cache hit; RenderCamera
        // prepares that ordering when the retained image actually needs refreshing.
        const std::array<int64_t,3> currentRevision{settings->get_ColorLayerRevision(),
            environment?environment->get_Revision():0,settings->get_AutomaticUiInvalidation()?1:0};
        auto revision=ColorLayerRevisions.find(camera);
        if(revision==ColorLayerRevisions.end() || revision->second!=currentRevision) {
            ActiveRenderTarget=RenderManager2DBridge->SelectCameraTarget(target);
            auto* context=Bootstrap.GetDeviceContext();
            ID3D11ShaderResourceView* empty=nullptr;context->PSSetShaderResources(0,1,&empty);
            const float transparent[4]={0,0,0,0};context->ClearRenderTargetView(ActiveRenderTarget->TargetView.Get(),transparent);
            bool rendered=false;
            try {
                rendered=RenderCamera(camera,false);
                context->OMSetRenderTargets(0,nullptr,nullptr);
            } catch(...) {
                context->OMSetRenderTargets(0,nullptr,nullptr);
                ActiveRenderTarget=nullptr;RenderManager2DBridge->SelectCameraTarget(nullptr);
                ColorLayerRevisions.erase(camera);throw;
            }
            ActiveRenderTarget=nullptr;RenderManager2DBridge->SelectCameraTarget(nullptr);
            if (!rendered || !OutputReadiness.IsComplete()) {
                // RenderCamera can finish its traversal while an asynchronous shader is still unavailable.
                // Such a partial layer must be retried, never promoted into either level of retained color.
                ColorLayerRevisions.erase(camera);
                return false;
            }
            // Keep the pre-render revision: any mutation during the pass requires another refresh.
            ColorLayerRevisions[camera]=currentRevision;
        }
        if(firstCamera) {
            auto clear=camera->get_ClearSettings();
            auto color=clear.get_ClearColorEnabled()?clear.get_ClearColor():float4(0,0,0,1);
            ClearBackBuffer(color.X.ToSingle(),color.Y.ToSingle(),color.Z.ToSingle(),color.W.ToSingle());
        }
        auto clear=camera->get_ClearSettings();UINT flags=0;
        if(clear.get_ClearDepthEnabled())flags|=D3D11_CLEAR_DEPTH;
        if(clear.get_ClearStencilEnabled())flags|=D3D11_CLEAR_STENCIL;
        if(flags)Bootstrap.GetDeviceContext()->ClearDepthStencilView(OutputBootstrap->GetDepthStencilView(),flags,clear.get_ClearDepth(),clear.get_ClearStencil());
        const bool composed=RenderManager2DBridge->CompositeColorLayer(target);
        OutputReadiness.ObservePass(composed);return composed;
    }

    bool Win32RenderManager3D::RenderCamera(ICamera* camera, bool clearColorBuffer) {
#ifdef HELENGINE_LIGHTMAP
        CurrentLightmapCamera=camera;Win32SceneLightmap::Unbind(Bootstrap.GetDeviceContext());
#endif
        HELENGINE_TRACY_ZONE_N("D3D11.RenderCamera");
        HELENGINE_TRACY_GPU_ZONE_N("D3D11.RenderCamera");
        HELENGINE_TRACY_DETAIL_GPU("Camera/output=" + camera->get_OutputWindowTag().raw()
            + "/layer=" + std::to_string(camera->get_LayerMask())
            + "/order=" + std::to_string(camera->get_CameraDrawOrder()));
#ifdef HELENGINE_VOXEL_GI
        const bool debugMain=SceneGi && SceneGi->IsDebugSpheresEnabled() && camera==GiDebugMainCamera;
        const bool debugGlass=SceneGi && SceneGi->IsDebugSpheresEnabled() && camera==GiDebugGlassCamera;
#endif
        bool indirectOnly=false;
#ifdef HELENGINE_VOXEL_GI
        indirectOnly=SceneGi && SceneGi->IsIndirectOnly() && (camera==GiDebugMainCamera || camera==GiDebugGlassCamera);
#endif
        Win32SceneInk::Unbind(Bootstrap.GetDeviceContext());
        auto toonRegistration=CameraToonPasses.find(camera);
        Win32CameraToonPass* toonPass=toonRegistration!=CameraToonPasses.end() ? toonRegistration->second.get() : nullptr;
        const bool sharedReceiver=SceneSsgi && (camera==SsgiFirstCamera || camera==SsgiSecondCamera);
        Win32SceneSsgi::ClearBindings(Bootstrap.GetDeviceContext());

        // Empty outputs own one complete fallback clear; skip the normal color/depth clears.
        // GI diagnostics still render their dedicated content even with an empty scene mask.
        bool emptyOutput = camera->get_LayerMask() == 0 && !ActiveRenderTarget;
#ifdef HELENGINE_VOXEL_GI
        emptyOutput = emptyOutput && !debugMain && !debugGlass;
#endif
        if (emptyOutput) {
            HELENGINE_TRACY_ZONE_N("Camera.EmptyOutput"); HELENGINE_TRACY_GPU_ZONE_N("Camera.EmptyOutput");
            ClearBackBuffer(0.0f, 0.0f, 0.0f, AlphaMode == Win32RenderAlphaMode::Premultiplied ? 0.0f : 1.0f);
            OutputReadiness.ObservePass(RenderManager2DBridge->IsPipelineReady());
            return true;
        }
        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        ID3D11RenderTargetView* renderTargetView = ActiveRenderTarget ? ActiveRenderTarget->TargetView.Get() : OutputBootstrap->GetRenderTargetView();
        ID3D11DepthStencilView* depthStencilView = ActiveRenderTarget ? ActiveRenderTarget->DepthView.Get() : OutputBootstrap->GetDepthStencilView();

        {
            HELENGINE_TRACY_DETAIL_GPU("Output.BindRenderTargets");
            context->OMSetRenderTargets(1, &renderTargetView, depthStencilView);
        }

        CameraClearSettings clearSettings = camera->get_ClearSettings();
        bool shouldClearColor=clearColorBuffer;
#ifdef HELENGINE_VOXEL_GI
        shouldClearColor=shouldClearColor || debugMain;
#endif
        if (shouldClearColor) {
            HELENGINE_TRACY_ZONE_N("Camera.ClearColor"); HELENGINE_TRACY_GPU_ZONE_N("Camera.ClearColor");
            // A cropped pass can be first in its output; preserve the source presentation's clear alpha.
            const auto cropSource = CameraCropSources.find(camera);
            CameraClearSettings colorSettings = cropSource == CameraCropSources.end()
                ? clearSettings : cropSource->second->get_ClearSettings();
            float4 clearColor = colorSettings.get_ClearColorEnabled() ? colorSettings.get_ClearColor() : float4(0.0f, 0.0f, 0.0f, 1.0f);
#ifdef HELENGINE_VOXEL_GI
            if(debugMain) clearColor=float4(0.08f,0.08f,0.08f,1);
#endif
            if(indirectOnly || (sharedReceiver && SsgiIndirectOnly)) clearColor=float4(0,0,0,clearColor.W);
            if(ActiveRenderTarget?ActiveRenderTarget->LinearHdrColor:OutputBootstrap->IsHdrOutput()) clearColor=float4(DirectX11OutputColorState::DecodeSrgb(clearColor.X.ToSingle()),DirectX11OutputColorState::DecodeSrgb(clearColor.Y.ToSingle()),DirectX11OutputColorState::DecodeSrgb(clearColor.Z.ToSingle()),clearColor.W);
            const float clearColorValues[] = { clearColor.X.ToSingle(), clearColor.Y.ToSingle(), clearColor.Z.ToSingle(), clearColor.W.ToSingle() };
            if (ActiveRenderTarget || AlphaMode == Win32RenderAlphaMode::Premultiplied) {
                float4 premultipliedClearColor = ResolvePremultipliedClearColor(clearColor);
#ifdef HELENGINE_VOXEL_GI
                if(debugMain) premultipliedClearColor=clearColor;
#endif
                if(indirectOnly || (sharedReceiver && SsgiIndirectOnly)) premultipliedClearColor=float4(0,0,0,premultipliedClearColor.W);
                const float premultipliedClearColorValues[] = { premultipliedClearColor.X.ToSingle(), premultipliedClearColor.Y.ToSingle(), premultipliedClearColor.Z.ToSingle(), premultipliedClearColor.W.ToSingle() };
                context->ClearRenderTargetView(renderTargetView, premultipliedClearColorValues);
            } else {
                context->ClearRenderTargetView(renderTargetView, clearColorValues);
            }
        }

        UINT clearFlags = 0;
        if (clearSettings.get_ClearDepthEnabled()) {
            clearFlags |= D3D11_CLEAR_DEPTH;
        }
        if (clearSettings.get_ClearStencilEnabled()) {
            clearFlags |= D3D11_CLEAR_STENCIL;
        }
        if (clearFlags != 0 && depthStencilView != nullptr) {
            HELENGINE_TRACY_ZONE_N("Camera.ClearDepth"); HELENGINE_TRACY_GPU_ZONE_N("Camera.ClearDepth");
            context->ClearDepthStencilView(depthStencilView, clearFlags, clearSettings.get_ClearDepth(), clearSettings.get_ClearStencil());
        }

#ifdef HELENGINE_VOXEL_GI
        if(debugMain || debugGlass) {
            const D3D11_VIEWPORT viewport=ResolveViewport(camera);context->RSSetViewports(1,&viewport);
            if(debugMain) {
                if(!depthStencilView) throw std::logic_error("Voxel sphere diagnostics require the output depth attachment.");
                context->ClearDepthStencilView(depthStencilView,D3D11_CLEAR_DEPTH,1,0);
                const auto projection=StoreMatrix(BuildSceneViewProjection(camera,viewport));
                SceneGi->DrawDebugSpheres(context,&projection._11);
            }
            RenderManager2DBridge->RenderCamera(camera);OutputReadiness.ObservePass(RenderManager2DBridge->IsPipelineReady());return true;
        }
#endif

        // A UI-only pass still performs its authored clears and normal 2D rendering,
        // but needs no 3D camera constants, light snapshots or material preparation.
        bool uiOnly = PipelinePrepared && !toonPass && !SceneSsgi && !SceneInk
            && CameraTemporalPasses.count(camera)==0
            && camera->get_RenderQueue3D()->get_Count()==0;
#ifdef HELENGINE_VOXEL_GI
        uiOnly = uiOnly && !SceneGi;
#endif
        if(uiOnly) {
            RenderManager2DBridge->RenderCamera(camera);
            OutputReadiness.ObservePass(RenderManager2DBridge->IsPipelineReady());
            return true;
        }

        const bool toonReady=(toonPass==nullptr || toonPass->TryPrepare()) && (!sharedReceiver || LastSsgiUpdateSeconds==SsgiOwner->get_TotalElapsedSeconds());
        if(!PipelinePrepared || !toonReady) {
            OutputReadiness.ObservePass(false);
            RenderManager2DBridge->RenderCamera(camera);
            OutputReadiness.ObservePass(RenderManager2DBridge->IsPipelineReady());
            return true;
        }
        context->IASetInputLayout(InputLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11Buffer* transformBuffer = TransformBuffer.Get();
        context->VSSetConstantBuffers(0, 1, &transformBuffer);
        context->PSSetConstantBuffers(0, 1, &transformBuffer);
        MaterialRasterizers.Bind(context, D3D11_CULL_NONE, (!ActiveRenderTarget && OutputBootstrap->GetSampleCount() == 4));
        context->OMSetDepthStencilState(DepthStencilState.Get(), 0);

        const D3D11_VIEWPORT viewport = ResolveViewport(camera);
        context->RSSetViewports(1, &viewport);
        if (!HasWrittenRenderSnapshot) {
            AppendRenderDiagnosticsLine(
                "3d.render_camera viewport="
                + std::to_string(viewport.TopLeftX) + ","
                + std::to_string(viewport.TopLeftY) + ","
                + std::to_string(viewport.Width) + ","
                + std::to_string(viewport.Height));
        }

        Entity* cameraParent = camera->get_Parent();
        float3 cameraPosition = cameraParent->get_Position();
        float4 cameraOrientation = cameraParent->get_Orientation();
        float3 cameraForward = float4::RotateVector(float3(0.0f, 0.0f, -1.0f), cameraOrientation);
        float3 cameraUp = float4::RotateVector(float3(0.0f, 1.0f, 0.0f), cameraOrientation);
        float3 cameraTarget = cameraPosition + cameraForward;
        CurrentCameraPosition = cameraPosition;

        ::float4x4 view;
        float4x4::CreateLookAt__ref0_ref1_ref2_out3(cameraPosition, cameraTarget, cameraUp, view);
        const float aspectRatio = viewport.Height > 0.0f ? viewport.Width / viewport.Height : 1.0f;
        const RealEvaluation CameraFieldOfViewRadians = camera->get_FieldOfView();
        RealEvaluation nearPlaneDistance = camera->get_NearPlaneDistance();
        if (nearPlaneDistance <= 0.0f) {
            nearPlaneDistance = 0.1f;
        }

        RealEvaluation farPlaneDistance = camera->get_FarPlaneDistance();
        if (farPlaneDistance <= nearPlaneDistance) {
            farPlaneDistance = nearPlaneDistance + 0.1f;
        }

        ::float4x4 projection;
        float4x4::CreatePerspectiveFieldOfView__out4(CameraFieldOfViewRadians, aspectRatio, nearPlaneDistance, farPlaneDistance, projection);
        float4x4::Multiply__ref0_ref1_out2(view, projection, CurrentViewProjection);

        std::vector<LightComponent*> visibleLights = UsesSceneInk(camera) ? SnapshotInkLights() : SnapshotVisibleLights(camera);
        if (!HasWrittenRenderSnapshot) {
            AppendRenderDiagnosticsLine("3d.visible_lights=" + std::to_string(visibleLights.size()));
        }
        PrepareForwardLightState(visibleLights);
        PrepareShadowState(camera, visibleLights);
        context->OMSetRenderTargets(1, &renderTargetView, depthStencilView);
        context->RSSetViewports(1, &viewport);
        MaterialRasterizers.Bind(context, D3D11_CULL_NONE, (!ActiveRenderTarget && OutputBootstrap->GetSampleCount() == 4));
        context->OMSetDepthStencilState(DepthStencilState.Get(), 0);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if (ActiveRenderTarget || AlphaMode == Win32RenderAlphaMode::Premultiplied) {
            RenderManager2DBridge->BindPremultipliedDestinationBlendState();
        }

        if (!HasWrittenRenderSnapshot) {
            AppendRenderSnapshotLine(
                "camera position=" + std::to_string(cameraPosition.X.ToDouble()) + "," + std::to_string(cameraPosition.Y.ToDouble()) + "," + std::to_string(cameraPosition.Z.ToDouble()) +
                " forward=" + std::to_string(cameraForward.X.ToDouble()) + "," + std::to_string(cameraForward.Y.ToDouble()) + "," + std::to_string(cameraForward.Z.ToDouble()) +
                " up=" + std::to_string(cameraUp.X.ToDouble()) + "," + std::to_string(cameraUp.Y.ToDouble()) + "," + std::to_string(cameraUp.Z.ToDouble()));
            AppendRenderSnapshotLine(
                "viewport=" + std::to_string(viewport.TopLeftX) + "," + std::to_string(viewport.TopLeftY) + "," + std::to_string(viewport.Width) + "," + std::to_string(viewport.Height));
            AppendRenderSnapshotLine("camera fieldOfView=" + std::to_string(CameraFieldOfViewRadians.ToDouble()));
            AppendRenderSnapshotLine(
                "viewProjection rows="
                "[" + std::to_string(CurrentViewProjection.M11.ToDouble()) + "," + std::to_string(CurrentViewProjection.M12.ToDouble()) + "," + std::to_string(CurrentViewProjection.M13.ToDouble()) + "," + std::to_string(CurrentViewProjection.M14.ToDouble()) + "]"
                "[" + std::to_string(CurrentViewProjection.M21.ToDouble()) + "," + std::to_string(CurrentViewProjection.M22.ToDouble()) + "," + std::to_string(CurrentViewProjection.M23.ToDouble()) + "," + std::to_string(CurrentViewProjection.M24.ToDouble()) + "]"
                "[" + std::to_string(CurrentViewProjection.M31.ToDouble()) + "," + std::to_string(CurrentViewProjection.M32.ToDouble()) + "," + std::to_string(CurrentViewProjection.M33.ToDouble()) + "," + std::to_string(CurrentViewProjection.M34.ToDouble()) + "]"
                "[" + std::to_string(CurrentViewProjection.M41.ToDouble()) + "," + std::to_string(CurrentViewProjection.M42.ToDouble()) + "," + std::to_string(CurrentViewProjection.M43.ToDouble()) + "," + std::to_string(CurrentViewProjection.M44.ToDouble()) + "]");
        }

        IRenderQueue3D* renderQueue = camera->get_RenderQueue3D();
        const ::float4x4 unjitteredViewProjection=CurrentViewProjection;
        Win32CameraTemporalPass* temporal=nullptr;
        const auto temporalRegistration=CameraTemporalPasses.find(camera);
        if(toonPass && temporalRegistration!=CameraTemporalPasses.end() && Bootstrap.GetDlssMode()!=0 && Bootstrap.GetDlss().IsAvailable()) {
            auto* candidate=temporalRegistration->second.get();
            if(candidate->Prepare(Bootstrap.GetDlss(),Bootstrap.GetDlssMode(),static_cast<UINT>(std::ceil(viewport.Width)),static_cast<UINT>(std::ceil(viewport.Height)),Bootstrap.GetDynamicResolutionScale())) {
                temporal=candidate;const auto& bounds=temporal->GetSettings();
                const double outputWidth=std::ceil(viewport.Width),outputHeight=std::ceil(viewport.Height);
                // A shared scalar produces independently rounded integer extents. Half-pixel intervals preserve valid odd-size SDK ranges.
                const double minimum=std::max((bounds.renderWidthMin-0.5)/outputWidth,(bounds.renderHeightMin-0.5)/outputHeight);
                const double maximum=std::min(1.0,std::min((bounds.renderWidthMax+0.499999)/outputWidth,(bounds.renderHeightMax+0.499999)/outputHeight));
                const double optimal=std::clamp(std::min(bounds.optimalRenderWidth/outputWidth,bounds.optimalRenderHeight/outputHeight),minimum,maximum);
                Bootstrap.RegisterDlssScaleBounds(CameraTemporalIds.at(camera),minimum,maximum,optimal);
                const auto jitter=temporal->GetJitter();const auto internal=temporal->Viewport();
                auto jitteredProjection=projection;jitteredProjection.M31-=2.0f*jitter.x/internal.Width;jitteredProjection.M32+=2.0f*jitter.y/internal.Height;
                float4x4::Multiply__ref0_ref1_out2(view,jitteredProjection,CurrentViewProjection);
                temporal->BeginColor(context);ActiveTemporalPass=temporal;NativeResolutionPass=false;
            }
        }
        const auto geometryViewport=temporal?temporal->Viewport():viewport;
        const bool simpleForward=toonPass && toonPass->IsSimpleForward() && !temporal;
        if (toonPass != nullptr) {
            if (!HasWrittenRenderSnapshot) {
                AppendRenderDiagnosticsLine("3d.camera_toon active=1 viewport=" + std::to_string(viewport.TopLeftX) + ","
                    + std::to_string(viewport.TopLeftY) + "," + std::to_string(viewport.Width) + "," + std::to_string(viewport.Height)
                    + " samples=" + std::to_string(OutputBootstrap->GetSampleCount()));
            }
            // Native UI and ink share b13 across separate shader passes; each camera starts with ink disabled.
            Win32SceneInk::Unbind(context);
            if(simpleForward) toonPass->BeginForward(context,renderTargetView,depthStencilView,viewport,OutputBootstrap->IsHdrOutput());
            else toonPass->Begin(context, geometryViewport, temporal?1:OutputBootstrap->GetSampleCount(), static_cast<float>(nearPlaneDistance.ToDouble()), static_cast<float>(farPlaneDistance.ToDouble()),false,temporal?std::min(1.0f,std::min(geometryViewport.Width/viewport.Width,geometryViewport.Height/viewport.Height)):1.0f);
        }
        if (renderQueue != nullptr) {
            // The depth-only slab uses this camera's projection and target, so color composition order cannot put embedded objects on top.
            if(toonPass) RenderCameraDepthOccluder(camera);
            HELENGINE_TRACY_ZONE_N("Render.ExtractAndBuild");
            ActiveToonPass = toonPass;SsgiReceiverActive=sharedReceiver;
            if(SceneSsgi && !sharedReceiver) Win32SceneSsgi::ClearBindings(context);
            try {
                BeginStaticDrawables(camera,0);
                if(auto* orderedQueue=dynamic_cast<RenderList3D*>(renderQueue)) orderedQueue->VisitCameraOrdered(this,camera);
                else renderQueue->VisitOrdered(this);
                EndStaticDrawables();
            } catch (...) {
                ActiveStaticQueue=nullptr;ActiveToonPass = nullptr;SsgiReceiverActive=false;Win32SceneSsgi::ClearBindings(context);
                throw;
            }
            ActiveToonPass = nullptr;SsgiReceiverActive=false;
        }
        if (toonPass != nullptr) {
            if(sharedReceiver) SceneSsgi->BindReceiver(context);
#ifdef HELENGINE_VOXEL_GI
            if(indirectOnly) SceneGi->Bind(context);
#endif
            if(simpleForward) toonPass->EndForward(context);
            else toonPass->Composite(context, temporal?temporal->GetColorTarget():renderTargetView, temporal?nullptr:depthStencilView, geometryViewport, indirectOnly, temporal!=nullptr,OutputBootstrap->IsHdrOutput());
#ifdef HELENGINE_VOXEL_GI
            if(indirectOnly) {ID3D11Buffer* buffer=nullptr;ID3D11ShaderResourceView* view=nullptr;context->PSSetConstantBuffers(9,1,&buffer);context->PSSetShaderResources(17,1,&view);}
#endif
            Win32SceneSsgi::ClearBindings(context);
        }

        if(temporal) {
            CurrentViewProjection=unjitteredViewProjection;
            temporal->BeginMotion(context,StoreMatrix(unjitteredViewProjection));TemporalMotionPass=true;ActiveToonPass=toonPass;
            try {
                BeginStaticDrawables(camera,TemporalMotionPass?1:2);
                if(renderQueue) {if(auto* ordered=dynamic_cast<RenderList3D*>(renderQueue)) ordered->VisitCameraOrdered(this,camera);else renderQueue->VisitOrdered(this);}
                EndStaticDrawables();
            } catch(...) {ActiveStaticQueue=nullptr;TemporalMotionPass=false;ActiveTemporalPass=nullptr;ActiveToonPass=nullptr;throw;}
            TemporalMotionPass=false;ActiveToonPass=nullptr;
            sl::Constants constants{};const auto nativeProjection=StoreMatrix(projection);std::memcpy(&constants.cameraViewToClip,&nativeProjection,sizeof(nativeProjection));
            DirectX::XMFLOAT4X4 inverseProjection;DirectX::XMStoreFloat4x4(&inverseProjection,DirectX::XMMatrixInverse(nullptr,DirectX::XMLoadFloat4x4(&nativeProjection)));std::memcpy(&constants.clipToCameraView,&inverseProjection,sizeof(inverseProjection));
            DirectX::XMFLOAT4X4 identity;DirectX::XMStoreFloat4x4(&identity,DirectX::XMMatrixIdentity());std::memcpy(&constants.clipToLensClip,&identity,sizeof(identity));
            const auto right=float4::RotateVector(float3(1,0,0),cameraOrientation);
            constants.cameraPos={cameraPosition.X.ToSingle(),cameraPosition.Y.ToSingle(),cameraPosition.Z.ToSingle()};constants.cameraUp={cameraUp.X.ToSingle(),cameraUp.Y.ToSingle(),cameraUp.Z.ToSingle()};constants.cameraRight={right.X.ToSingle(),right.Y.ToSingle(),right.Z.ToSingle()};constants.cameraFwd={cameraForward.X.ToSingle(),cameraForward.Y.ToSingle(),cameraForward.Z.ToSingle()};
            constants.cameraNear=static_cast<float>(nearPlaneDistance.ToDouble());constants.cameraFar=static_cast<float>(farPlaneDistance.ToDouble());constants.cameraFOV=static_cast<float>(CameraFieldOfViewRadians.ToDouble());constants.cameraAspectRatio=aspectRatio;
            if(!temporal->Evaluate(Bootstrap.GetDlss(),CameraTemporalIds.at(camera),context,constants)) {ActiveTemporalPass=nullptr;DlssEvaluated=false;return RenderCamera(camera,false);}
            DlssEvaluated=true;const auto& effects=toonPass->GetEffects();temporal->Present(context,renderTargetView,viewport,OutputBootstrap->IsHdrOutput(),effects.OutputExposure(OutputBootstrap->IsHdrOutput()),effects.ToneMappingEnabled,toonPass->GetDisplayLut());
            Win32SceneInk::Unbind(context);
            if (!temporal->IsMotionDebugEnabled()) {
            // Retain the color-pass view before Begin switches this camera to its separately cached native targets.
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> nativeOcclusionDepth=toonPass->GetDepthView();
            toonPass->Begin(context,viewport,1,static_cast<float>(nearPlaneDistance.ToDouble()),static_cast<float>(farPlaneDistance.ToDouble()),true);
            temporal->SeedNativeDepth(context,toonPass->GetDepthTarget(),nativeOcclusionDepth.Get());
            NativeResolutionPass=true;ActiveToonPass=toonPass;
            try {
                BeginStaticDrawables(camera,TemporalMotionPass?1:2);
                if(renderQueue) {if(auto* ordered=dynamic_cast<RenderList3D*>(renderQueue)) ordered->VisitCameraOrdered(this,camera);else renderQueue->VisitOrdered(this);}
                EndStaticDrawables();
            } catch(...) {ActiveStaticQueue=nullptr;NativeResolutionPass=false;ActiveTemporalPass=nullptr;ActiveToonPass=nullptr;throw;}
            NativeResolutionPass=false;ActiveTemporalPass=nullptr;ActiveToonPass=nullptr;
            toonPass->Composite(context,renderTargetView,depthStencilView,viewport,indirectOnly);
            } else { ActiveTemporalPass=nullptr; ActiveToonPass=nullptr; }
        }
        if (toonPass && CameraCropSources.find(camera) == CameraCropSources.end() && (OutputBootstrap == &Bootstrap || camera == InkSecondCamera)) {
            const ::int4 dimensions(static_cast<int>(std::ceil(geometryViewport.Width)), static_cast<int>(std::ceil(geometryViewport.Height)),
                static_cast<int>(std::ceil(viewport.Width)), static_cast<int>(std::ceil(viewport.Height)));
            if (dimensions.X != SceneRenderResolution.X || dimensions.Y != SceneRenderResolution.Y || dimensions.Z != SceneRenderResolution.Z || dimensions.W != SceneRenderResolution.W) {
                AppendRenderDiagnosticsLine("dlss.scene internal="+std::to_string(dimensions.X)+"x"+std::to_string(dimensions.Y)
                    +" output="+std::to_string(dimensions.Z)+"x"+std::to_string(dimensions.W)+" status="+std::to_string(GetDlssStatus())
                    +" reason="+Bootstrap.GetDlss().GetUnavailableReason());
            }
            SceneRenderResolution = dimensions;
        }
        Win32SceneInk::Unbind(context);
        RenderManager2DBridge->RenderCamera(camera);
        OutputReadiness.ObservePass(RenderManager2DBridge->IsPipelineReady());
        return true;
    }

    /// Copies the currently visible authored lights relevant to one camera into a render-ready list.
    std::vector<LightComponent*> Win32RenderManager3D::SnapshotVisibleLights(ICamera* camera) const {
        auto source=CameraCropSources.find(camera); if(source!=CameraCropSources.end()) camera=source->second;
        if (camera == nullptr) {
            throw new ArgumentNullException("camera");
        }

        std::vector<LightComponent*> lights;
        if (Core::get_Instance() == nullptr || Core::get_Instance()->get_ObjectManager() == nullptr) {
            return lights;
        }

        List<Entity*>* entities = Core::get_Instance()->get_ObjectManager()->get_Entities();
        if (entities == nullptr) {
            return lights;
        }

        for (int32_t entityIndex = 0; entityIndex < entities->Count(); entityIndex++) {
            Entity* entity = (*entities)[entityIndex];
            if (entity == nullptr || !entity->get_IsHierarchyEnabled()) {
                continue;
            } else if ((entity->get_LayerMask() & camera->get_LayerMask()) == 0) {
                continue;
            }

            List<Component*>* components = entity->get_Components();
            if (components == nullptr) {
                continue;
            }

            for (int32_t componentIndex = 0; componentIndex < components->Count(); componentIndex++) {
                Component* component = (*components)[componentIndex];
                LightComponent* light = dynamic_cast<LightComponent*>(component);
                if (light != nullptr) {
                    lights.push_back(light);
                }
            }
        }

        return lights;
    }

    /// Uploads the packed forward-light constant buffer used by built-in forward scene shaders.
    void Win32RenderManager3D::PrepareForwardLightState(const std::vector<LightComponent*>& lights) {
        HELENGINE_TRACY_DETAIL_GPU("Lights.PrepareForward");

        constexpr int32_t AmbientLightTypeValue = 3;

        Win32ForwardLightConstants constants {};
        ::float3 ambientLightColor(0.0f, 0.0f, 0.0f);
        int32_t packedLightCount = 0;
        const int32_t lightBudget = std::clamp(get_MaximumVisibleLights(), 0, 4);
        for (std::size_t lightIndex = 0; lightIndex < lights.size() && packedLightCount < lightBudget; lightIndex++) {
            LightComponent* light = lights[lightIndex];
            if (light == nullptr || light->get_Parent() == nullptr) {
                continue;
            }

            float4 color = light->get_Color();
            float intensity = light->get_Intensity();
            if (static_cast<int32_t>(light->get_LightType()) == AmbientLightTypeValue) {
                ambientLightColor.X += color.X * intensity;
                ambientLightColor.Y += color.Y * intensity;
                ambientLightColor.Z += color.Z * intensity;
                continue;
            }

            Win32ForwardLightSlotConstants slot {};
            slot.ColorAndType = DirectX::XMFLOAT4(
                static_cast<float>(color.X * intensity),
                static_cast<float>(color.Y * intensity),
                static_cast<float>(color.Z * intensity),
                static_cast<float>(light->get_LightType()));

            float3 lightDirection = LightDirectionUtility::GetEntityForwardDirection(light->get_Parent());
            slot.DirectionAndShadow = DirectX::XMFLOAT4(
                lightDirection.X.ToSingle(),
                lightDirection.Y.ToSingle(),
                lightDirection.Z.ToSingle(),
                light->get_ShadowStrength());

            if (PointLightComponent* pointLight = dynamic_cast<PointLightComponent*>(light)) {
                float3 lightPosition = pointLight->get_Parent()->get_Position();
                slot.PositionAndRange = DirectX::XMFLOAT4(
                    lightPosition.X.ToSingle(),
                    lightPosition.Y.ToSingle(),
                    lightPosition.Z.ToSingle(),
                    pointLight->get_Range());
            } else if (SpotLightComponent* spotLight = dynamic_cast<SpotLightComponent*>(light)) {
                float3 lightPosition = spotLight->get_Parent()->get_Position();
                slot.PositionAndRange = DirectX::XMFLOAT4(
                    lightPosition.X.ToSingle(),
                    lightPosition.Y.ToSingle(),
                    lightPosition.Z.ToSingle(),
                    spotLight->get_Range());

                double innerRadians = static_cast<double>(spotLight->get_InnerConeAngleDegrees()) * (std::numbers::pi / 180.0);
                double outerRadians = static_cast<double>(spotLight->get_OuterConeAngleDegrees()) * (std::numbers::pi / 180.0);
                slot.SpotAngles = DirectX::XMFLOAT4(
                    static_cast<float>(std::cos(innerRadians)),
                    static_cast<float>(std::cos(outerRadians)),
                    0.0f,
                    0.0f);
            }

            if (packedLightCount == 0) {
                constants.Light0 = slot;
            } else if (packedLightCount == 1) {
                constants.Light1 = slot;
            } else if (packedLightCount == 2) {
                constants.Light2 = slot;
            } else if (packedLightCount == 3) {
                constants.Light3 = slot;
            }

            packedLightCount++;
        }

        constants.AmbientLightColor = DirectX::XMFLOAT4(
            ambientLightColor.X.ToSingle(),
            ambientLightColor.Y.ToSingle(),
            ambientLightColor.Z.ToSingle(),
            0.0f);
        constants.LightMetadata = DirectX::XMFLOAT4(static_cast<float>(packedLightCount), 0.0f, 0.0f, 0.0f);
        if (!HasWrittenRenderSnapshot) {
            AppendRenderDiagnosticsLine("3d.ambient_light=" + std::to_string(constants.AmbientLightColor.x) + "," + std::to_string(constants.AmbientLightColor.y) + "," + std::to_string(constants.AmbientLightColor.z));
            AppendRenderDiagnosticsLine("3d.packed_lights=" + std::to_string(packedLightCount));
            if (packedLightCount > 0) {
                AppendRenderSnapshotLine(
                    "light0 colorAndType="
                    + std::to_string(constants.Light0.ColorAndType.x) + ","
                    + std::to_string(constants.Light0.ColorAndType.y) + ","
                    + std::to_string(constants.Light0.ColorAndType.z) + ","
                    + std::to_string(constants.Light0.ColorAndType.w)
                    + " directionAndShadow="
                    + std::to_string(constants.Light0.DirectionAndShadow.x) + ","
                    + std::to_string(constants.Light0.DirectionAndShadow.y) + ","
                    + std::to_string(constants.Light0.DirectionAndShadow.z) + ","
                    + std::to_string(constants.Light0.DirectionAndShadow.w));
            }
        }

        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        context->UpdateSubresource(ForwardLightConstantBuffer.Get(), 0, nullptr, &constants, 0, 0);
        ID3D11Buffer* buffer = ForwardLightConstantBuffer.Get();
        context->PSSetConstantBuffers(1, 1, &buffer);
    }

    /// Uploads the packed shadow constant buffer and bindings for the active directional shadow light.
    void Win32RenderManager3D::PrepareShadowState(ICamera* camera, const std::vector<LightComponent*>& lights) {
        HELENGINE_TRACY_DETAIL_GPU("Shadows.Prepare");
        if (camera == nullptr) {
            throw new ArgumentNullException("camera");
        }


        const bool inkReceiver=UsesSceneInk(camera);
        if(inkReceiver) camera=InkFirstCamera;
        DirectionalLightComponent* light = FindPrimaryDirectionalShadowLight(lights);
        bool localReceiver=false;
        if(!inkReceiver && light==nullptr && get_ShadowsEnabled()) {
            for(auto* candidate : lights) {
                if(candidate && candidate->get_ShadowsEnabled()
                    && (dynamic_cast<PointLightComponent*>(candidate) || dynamic_cast<SpotLightComponent*>(candidate))) {
                    localReceiver=true;break;
                }
            }
        }
        ResizeDirectionalShadowMap(DirectionalShadowMapResolution,(inkReceiver || localReceiver)?1792:DirectionalShadowMapResolution);
        if (!HasWrittenRenderSnapshot) {
            AppendRenderDiagnosticsLine(std::string("3d.shadow_light=") + (light != nullptr ? "directional" : "none"));
            if (light != nullptr) {
                AppendRenderSnapshotLine(
                    "shadow light strength=" + std::to_string(light->get_ShadowStrength())
                    + " distance=" + std::to_string(light->get_ShadowDistance()));
            }
        }
        if (!inkReceiver) {
            if(light) RenderDirectionalShadowMap(camera,light);
            else if(localReceiver) {
                RenderLocalShadows(camera,lights,true,camera->get_LayerMask());
                // This camera reused the atlas; a later shared output must regenerate its own cached depths.
                LastInkShadowSeconds=-1;LastInkShadowLight=nullptr;
            }
        } else if(LastInkShadowSeconds!=InkOwner->get_TotalElapsedSeconds() || LastInkShadowLight!=light) {
            bool directionalRendered=false;
            if(light) {
                BuildInkShadowCascades(light);
                if(InkShadowCascades.HasReceivers) {RenderDirectionalShadowMap(camera,light);InkShadowDraws+=2;directionalRendered=true;}
            }
            RenderLocalShadows(camera,lights,!directionalRendered,InkFirstCamera->get_LayerMask()|InkSecondCamera->get_LayerMask());
            LastInkShadowSeconds=InkOwner->get_TotalElapsedSeconds();LastInkShadowLight=light;
        }
        if(inkReceiver && !InkShadowCascades.HasReceivers) light=nullptr;

        Win32ShadowConstants constants {};
        if (light != nullptr) {
            ::float4x4 worldToShadowClip = inkReceiver?InkShadowMatrices[0]:BuildDirectionalShadowViewProjection(camera, light);
            ::float4x4 transposedWorldToShadowClip;
            float4x4::Transpose__ref0_out1(worldToShadowClip, transposedWorldToShadowClip);

            constants.ShadowMetadata = DirectX::XMFLOAT4(
                1.0f,
                1.0f / static_cast<float>(ShadowMapEdge),
                1.0f / static_cast<float>(ShadowMapHeight),
                1.0f);
            Win32ShadowLightSlotConstants slot {};
            slot.AtlasRect = DirectX::XMFLOAT4(0.0f, 0.0f, inkReceiver?.5f:1.0f, inkReceiver?1024.0f/1792.0f:1.0f);
            if(inkReceiver) {
                ::float4x4 secondTranspose;
                float4x4::Transpose__ref0_out1(InkShadowMatrices[1],secondTranspose);
                constants.CascadeWorldToShadowClip=StoreMatrix(secondTranspose);
                constants.CascadeAtlasRect=DirectX::XMFLOAT4(.5f,0,.5f,1024.0f/1792.0f);
                const auto& plane=InkShadowCascades.DepthPlane;const auto& depths=InkShadowCascades.Depths;
                constants.CascadeDepthPlane=DirectX::XMFLOAT4(plane[0].ToSingle(),plane[1].ToSingle(),plane[2].ToSingle(),plane[3].ToSingle());
                constants.CascadeDepths=DirectX::XMFLOAT4(depths[0].ToSingle(),depths[1].ToSingle(),depths[2].ToSingle(),2);
            }
            slot.Metadata = DirectX::XMFLOAT4(1.0f, light->get_ShadowStrength(), 1.0f, 0.0f);
            slot.WorldToShadowClip = StoreMatrix(transposedWorldToShadowClip);
            int32_t packedIndex=0;
            for(LightComponent* candidate : lights) {
                if(candidate==nullptr || candidate->get_Parent()==nullptr || static_cast<int32_t>(candidate->get_LightType())==3) continue;
                if(candidate==light) break;
                ++packedIndex;
            }
            if(packedIndex==0) constants.Light0=slot;
            else if(packedIndex==1) constants.Light1=slot;
            else if(packedIndex==2) constants.Light2=slot;
            else if(packedIndex==3) constants.Light3=slot;
            else throw std::logic_error("Directional shadow light must belong to a packed forward-light slot.");
        }

        if(inkReceiver || localReceiver) {
            constants.ShadowMetadata=DirectX::XMFLOAT4(1,1.0f/ShadowMapEdge,1.0f/ShadowMapHeight,1);
            unsigned tile=0;
            for(unsigned index=0;index<lights.size() && index<4;++index) {
                auto* point=dynamic_cast<PointLightComponent*>(lights[index]);
                auto* spot=dynamic_cast<SpotLightComponent*>(lights[index]);
                if(point) {
                    if(point->get_ShadowsEnabled() && get_ShadowsEnabled()) {
                        Win32ShadowLightSlotConstants slot{};
                        slot.AtlasRect=DirectX::XMFLOAT4(tile*.25f,1024.0f/1792.0f,.25f,768.0f/1792.0f);
                        slot.Metadata=DirectX::XMFLOAT4(1,point->get_ShadowStrength(),3,0);
                        for(unsigned face=0;face<6;++face) {
                            auto matrix=BuildPointShadowViewProjection(point,face);::float4x4 transposed;
                            float4x4::Transpose__ref0_out1(matrix,transposed);
                            constants.PointShadowMatrices[index*6+face]=StoreMatrix(transposed);
                        }
                        if(index==0) constants.Light0=slot;else if(index==1) constants.Light1=slot;
                        else if(index==2) constants.Light2=slot;else constants.Light3=slot;
                    }
                    ++tile;continue;
                }
                if(!spot) continue;
                if(spot->get_ShadowsEnabled() && get_ShadowsEnabled()) {
                    auto matrix=BuildSpotShadowViewProjection(spot);::float4x4 transposed;
                    float4x4::Transpose__ref0_out1(matrix,transposed);
                    Win32ShadowLightSlotConstants slot{};
                    slot.AtlasRect=DirectX::XMFLOAT4(tile*.25f,1024.0f/1792.0f,.25f,512.0f/1792.0f);
                    slot.Metadata=DirectX::XMFLOAT4(1,spot->get_ShadowStrength(),2,0);
                    slot.WorldToShadowClip=StoreMatrix(transposed);
                    if(index==0) constants.Light0=slot;else if(index==1) constants.Light1=slot;
                    else if(index==2) constants.Light2=slot;else constants.Light3=slot;
                }
                ++tile;
            }
        }

        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        context->UpdateSubresource(ShadowConstantBuffer.Get(), 0, nullptr, &constants, 0, 0);
        ID3D11Buffer* buffer = ShadowConstantBuffer.Get();
        context->PSSetConstantBuffers(2, 1, &buffer);

        ID3D11ShaderResourceView* shadowShaderResourceView = (light != nullptr || inkReceiver || localReceiver) ? ShadowMapShaderResourceView.Get() : nullptr;
        context->PSSetShaderResources(1, 1, &shadowShaderResourceView);
        ID3D11SamplerState* shadowSamplerState = (light != nullptr || inkReceiver || localReceiver) ? ShadowSamplerState.Get() : nullptr;
        context->PSSetSamplers(1, 1, &shadowSamplerState);
        ID3D11ShaderResourceView* pointShadowShaderResources[4] = { nullptr, nullptr, nullptr, nullptr };
        context->PSSetShaderResources(2, 4, pointShadowShaderResources);
        ID3D11SamplerState* pointShadowSamplerState = nullptr;
        context->PSSetSamplers(2, 1, &pointShadowSamplerState);
    }

    /// Finds the first visible shadow-enabled directional light affecting the current camera.
    DirectionalLightComponent* Win32RenderManager3D::FindPrimaryDirectionalShadowLight(const std::vector<LightComponent*>& lights) {
        if (!get_ShadowsEnabled() || get_MaximumVisibleLights() == 0) {
            return nullptr;
        }
        int32_t packedCount=0;
        const int32_t budget=std::clamp(get_MaximumVisibleLights(),0,4);
        for (std::size_t lightIndex = 0; lightIndex < lights.size() && packedCount<budget; lightIndex++) {
            LightComponent* candidate=lights[lightIndex];
            if(candidate==nullptr || candidate->get_Parent()==nullptr || static_cast<int32_t>(candidate->get_LightType())==3) continue;
            ++packedCount;
            DirectionalLightComponent* light = dynamic_cast<DirectionalLightComponent*>(candidate);
            if (light == nullptr || !light->get_ShadowsEnabled()) {
                continue;
            } else if (!light->get_Parent()->get_IsHierarchyEnabled()) {
                continue;
            }

            return light;
        }

        return nullptr;
    }

    /// <summary>Fits enabled bounds from both output masks while keeping off-slice upstream caster depth.</summary>
    void Win32RenderManager3D::BuildInkShadowCascades(DirectionalLightComponent* light) {
        using Point=InkShadowFitter::Point;
        using Plane=InkShadowFitter::Plane;
        auto& geometry=InkShadowGeometry;geometry.clear();
        auto* drawables=InkOwner->get_ObjectManager()->get_Drawables3D();
        geometry.reserve(drawables->Count());InkShadowCasters.clear();InkShadowCasters.reserve(drawables->Count());
        const auto layers=InkFirstCamera->get_LayerMask()|InkSecondCamera->get_LayerMask();
        for(int index=0;index<drawables->Count();++index) {
            auto* drawable=(*drawables)[index];
            if(!drawable || !drawable->get_Parent() || !drawable->get_Parent()->get_IsHierarchyEnabled() || (drawable->get_Parent()->get_LayerMask()&layers)==0) continue;
            auto* model=drawable->get_Model();if(!model) continue;
            auto* nativeModel=static_cast<Win32RuntimeModel*>(model);if(!nativeModel->VertexBuffer || nativeModel->VertexCount==0) continue;
            const auto minimum=model->get_BoundsMin(),maximum=model->get_BoundsMax();const auto world=drawable->get_Parent()->get_WorldTransformMatrix();
            InkShadowFitter::Geometry bounds{};bounds.Layers=drawable->get_Parent()->get_LayerMask();bounds.Identity=drawable;bounds.ModelIdentity=model;
            bounds.StructuralState={minimum.X,minimum.Y,minimum.Z,maximum.X,maximum.Y,maximum.Z,
                RealMath::Sqrt(world.M11*world.M11+world.M12*world.M12+world.M13*world.M13),
                RealMath::Sqrt(world.M21*world.M21+world.M22*world.M22+world.M23*world.M23),
                RealMath::Sqrt(world.M31*world.M31+world.M32*world.M32+world.M33*world.M33),world.M41,world.M42,world.M43};
            for(unsigned corner=0;corner<8;++corner) {
                const Real x=(corner&1)?maximum.X:minimum.X,y=(corner&2)?maximum.Y:minimum.Y,z=(corner&4)?maximum.Z:minimum.Z;
                bounds.Corners[corner]={x*world.M11+y*world.M21+z*world.M31+world.M41,
                    x*world.M12+y*world.M22+z*world.M32+world.M42,x*world.M13+y*world.M23+z*world.M33+world.M43};
            }
            geometry.push_back(bounds);InkShadowCasters.push_back(drawable);
        }
        std::array<InkShadowFitter::Camera,2> cameras{};
        unsigned cameraIndex=0;
        for(auto* camera:{InkFirstCamera,InkSecondCamera}) {
            const auto viewport=ResolveSceneSsgiViewport(camera);
            const auto matrix=BuildSceneViewProjection(camera,viewport);auto& target=cameras[cameraIndex++];target.Layers=camera->get_LayerMask();
            target.Planes={Plane{matrix.M14+matrix.M11,matrix.M24+matrix.M21,matrix.M34+matrix.M31,matrix.M44+matrix.M41},
                Plane{matrix.M14-matrix.M11,matrix.M24-matrix.M21,matrix.M34-matrix.M31,matrix.M44-matrix.M41},
                Plane{matrix.M14+matrix.M12,matrix.M24+matrix.M22,matrix.M34+matrix.M32,matrix.M44+matrix.M42},
                Plane{matrix.M14-matrix.M12,matrix.M24-matrix.M22,matrix.M34-matrix.M32,matrix.M44-matrix.M42},
                Plane{matrix.M13,matrix.M23,matrix.M33,matrix.M43},Plane{matrix.M14-matrix.M13,matrix.M24-matrix.M23,matrix.M34-matrix.M33,matrix.M44-matrix.M43}};
            const auto position=camera->get_Parent()->get_Position();const auto orientation=camera->get_Parent()->get_Orientation();
            const auto forward=float4::RotateVector(float3(0,0,-1),orientation),up=float4::RotateVector(float3(0,1,0),orientation),right=float4::RotateVector(float3(1,0,0),orientation);
            const Real tangent=RealMath::Tan(camera->get_FieldOfView()*Real(.5)),aspect=Real(viewport.Width)/Real(viewport.Height);
            for(unsigned corner=0;corner<8;++corner) {
                const Real distance=(corner&4)?camera->get_FarPlaneDistance():camera->get_NearPlaneDistance();
                const Real horizontal=((corner&1)?Real(1):Real(-1))*distance*tangent*aspect,vertical=((corner&2)?Real(1):Real(-1))*distance*tangent;
                target.Corners[corner]={position.X+forward.X*distance+right.X*horizontal+up.X*vertical,
                    position.Y+forward.Y*distance+right.Y*horizontal+up.Y*vertical,position.Z+forward.Z*distance+right.Z*horizontal+up.Z*vertical};
            }
        }
        const auto position=InkFirstCamera->get_Parent()->get_Position();
        const auto forward=float4::RotateVector(float3(0,0,-1),InkFirstCamera->get_Parent()->get_Orientation());
        const Plane depth{forward.X,forward.Y,forward.Z,-float3::Dot(forward,position)};
        const auto lightForward=LightDirectionUtility::GetEntityForwardDirection(light->get_Parent());
        InkShadowCascades=InkShadowFitter::Fit(geometry,cameras,depth,InkFirstCamera->get_NearPlaneDistance(),InkFirstCamera->get_FarPlaneDistance(),Point{lightForward.X,lightForward.Y,lightForward.Z},InkShadowCascades);
        if(!InkShadowCascades.HasReceivers) {
            if(LastInkBudgetSeconds<0 || InkOwner->get_TotalElapsedSeconds()-LastInkBudgetSeconds>=1)
                RuntimeRenderDiagnostics::WriteHostEvent("scene-ink-cascades","count=0 reason=no_visible_receivers shadow_passes="+std::to_string(InkShadowDraws)+" passes_per_update=0 shared_outputs=2 shared_cube=1");
            return;
        }
        for(unsigned cascade=0;cascade<2;++cascade) {
            const auto& matrix=InkShadowCascades.Cascades[cascade].Matrix;auto& target=InkShadowMatrices[cascade];
            target.M11=matrix[0];target.M12=matrix[1];target.M13=matrix[2];target.M14=matrix[3];
            target.M21=matrix[4];target.M22=matrix[5];target.M23=matrix[6];target.M24=matrix[7];
            target.M31=matrix[8];target.M32=matrix[9];target.M33=matrix[10];target.M34=matrix[11];
            target.M41=matrix[12];target.M42=matrix[13];target.M43=matrix[14];target.M44=matrix[15];
        }
        const double seconds=InkOwner->get_TotalElapsedSeconds();
        if(LastInkBudgetSeconds<0 || seconds-LastInkBudgetSeconds>=1) {
            const auto& nearCascade=InkShadowCascades.Cascades[0];const auto& farCascade=InkShadowCascades.Cascades[1];const auto& depths=InkShadowCascades.Depths;
            RuntimeRenderDiagnostics::WriteHostEvent("scene-ink-cascades","count=2 tile_edge=1024 atlas=2048x1024 splits="+std::to_string(depths[0].ToDouble())+","+std::to_string(depths[1].ToDouble())+","+std::to_string(depths[2].ToDouble())
                +" extents="+std::to_string(nearCascade.Extent.ToDouble())+","+std::to_string(farCascade.Extent.ToDouble())+" world_texel="+std::to_string(nearCascade.WorldTexel.ToDouble())+","+std::to_string(farCascade.WorldTexel.ToDouble())
                +" incoming="+std::to_string(lightForward.X.ToDouble())+","+std::to_string(lightForward.Y.ToDouble())+","+std::to_string(lightForward.Z.ToDouble())+" ceiling_cos="+std::to_string(lightForward.Y.ToDouble())
                +" shadow_passes="+std::to_string(InkShadowDraws+2)+" directional_passes_per_update=2 shared_outputs=2 shared_cube=1");
        }
    }

    /// Renders the current scene depth from the active directional light into the shared shadow map.
    void Win32RenderManager3D::RenderDirectionalShadowMap(ICamera* camera, DirectionalLightComponent* light) {
        if (camera == nullptr) {
            throw new ArgumentNullException("camera");
        } else if (light == nullptr) {
            throw new ArgumentNullException("light");
        }


        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        ID3D11ShaderResourceView* nullShaderResourceView = nullptr;
        context->PSSetShaderResources(1, 1, &nullShaderResourceView);

        ID3D11DepthStencilView* depthStencilView = ShadowMapDepthStencilView.Get();
        context->OMSetRenderTargets(0, nullptr, depthStencilView);
        context->ClearDepthStencilView(depthStencilView, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

        D3D11_VIEWPORT viewport {};
        viewport.TopLeftX = 0.0f;
        viewport.TopLeftY = 0.0f;
        viewport.Width = static_cast<float>(ShadowMapEdge);
        viewport.Height = static_cast<float>(ShadowMapHeight);
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        context->RSSetViewports(1, &viewport);
        const bool inkReceiver=SceneInk && camera==InkFirstCamera;
        context->RSSetState(inkReceiver?InkShadowRasterizerState.Get():ShadowRasterizerState.Get());
        context->OMSetDepthStencilState(ShadowDepthStencilState.Get(), 0);
        context->IASetInputLayout(ShadowInputLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(ShadowVertexShader.Get(), nullptr, 0);
        context->PSSetShader(ShadowPixelShader.Get(), nullptr, 0);
        ID3D11Buffer* transformBuffer = ShadowTransformBuffer.Get();
        context->VSSetConstantBuffers(0, 1, &transformBuffer);

        CurrentShadowViewProjection = inkReceiver?InkShadowMatrices[0]:BuildDirectionalShadowViewProjection(camera, light);
        ActiveShadowCasters.clear();
        IsShadowPassActive = true;
        try {
            if(inkReceiver) {
                viewport.Width=viewport.Height=1024;
                for(unsigned cascade=0;cascade<2;++cascade) {
                    viewport.TopLeftX=static_cast<float>(cascade*1024);context->RSSetViewports(1,&viewport);
                    CurrentShadowViewProjection=InkShadowMatrices[cascade];ActiveShadowCasters.clear();
                    for(auto* drawable:InkShadowCasters) DrawDirectionalShadowCaster(drawable,CurrentShadowViewProjection);
                }
            } else {
            IRenderQueue3D* renderQueue = camera->get_RenderQueue3D();
            if (renderQueue != nullptr) {
                renderQueue->VisitOrdered(this);
            }
            auto peer = CameraShadowPeers.find(camera);
            if (peer != CameraShadowPeers.end() && peer->second->get_Parent()->get_IsHierarchyEnabled()) {
                IRenderQueue3D* peerQueue = peer->second->get_RenderQueue3D();
                if (peerQueue != nullptr) peerQueue->VisitOrdered(this);
            }
            }
        } catch (...) {
            ActiveShadowCasters.clear();
            IsShadowPassActive = false;
            throw;
        }

        IsShadowPassActive = false;
        ActiveShadowCasters.clear();
        // The atlas becomes a sampled texture immediately after this pass; release its depth output first.
        context->OMSetRenderTargets(0, nullptr, nullptr);
    }

    /// <summary>Projects one spot's authored cone from its current world transform into a finite perspective depth map.</summary>
    ::float4x4 Win32RenderManager3D::BuildSpotShadowViewProjection(SpotLightComponent* light) const {
        const double angle=light->get_OuterConeAngleDegrees();
        if(!(angle>0 && angle<89 && light->get_Range()>.02f)) throw std::logic_error("Spot shadow cone and range must define a finite perspective frustum.");
        auto position=light->get_Parent()->get_Position();
        auto forward=LightDirectionUtility::GetEntityForwardDirection(light->get_Parent());
        auto target=position+forward;
        float3 up=std::abs(forward.Y.ToDouble())>.95?float3(0,0,1):float3(0,1,0);
        ::float4x4 view,projection,result;
        float4x4::CreateLookAt__ref0_ref1_ref2_out3(position,target,up,view);
        float4x4::CreatePerspectiveFieldOfView__out4(angle*2*std::numbers::pi/180,1,.02f,light->get_Range(),projection);
        float4x4::Multiply__ref0_ref1_out2(view,projection,result);return result;
    }

    /// <summary>Projects a point-light face with the same dominant-axis convention used by ink receivers.</summary>
    ::float4x4 Win32RenderManager3D::BuildPointShadowViewProjection(PointLightComponent* light,unsigned face) const {
        if(!(light->get_Range()>.02f)) throw std::logic_error("Point shadow range must exceed its near plane.");
        auto axis=Win32PointShadowLayout::Direction(face),upAxis=Win32PointShadowLayout::Up(face);
        auto position=light->get_Parent()->get_Position();auto target=position+float3(axis[0],axis[1],axis[2]);
        float3 up(upAxis[0],upAxis[1],upAxis[2]);::float4x4 view,projection,result;
        float4x4::CreateLookAt__ref0_ref1_ref2_out3(position,target,up,view);
        float4x4::CreatePerspectiveFieldOfView__out4(std::numbers::pi/2,1,.02f,light->get_Range(),projection);
        float4x4::Multiply__ref0_ref1_out2(view,projection,result);return result;
    }

    /// <summary>Draws local-light shadow faces for the supplied camera's scene and explicit caster layers.</summary>
    void Win32RenderManager3D::RenderLocalShadows(ICamera* camera,const std::vector<LightComponent*>& lights,bool clearAtlas,uint16_t casterLayers) {
        auto* context=Bootstrap.GetDeviceContext();ID3D11ShaderResourceView* empty=nullptr;context->PSSetShaderResources(1,1,&empty);
        context->OMSetRenderTargets(0,nullptr,ShadowMapDepthStencilView.Get());
        if(clearAtlas) context->ClearDepthStencilView(ShadowMapDepthStencilView.Get(),D3D11_CLEAR_DEPTH,1,0);
        context->RSSetState(InkShadowRasterizerState.Get());context->OMSetDepthStencilState(ShadowDepthStencilState.Get(),0);
        context->IASetInputLayout(ShadowInputLayout.Get());context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(ShadowVertexShader.Get(),nullptr,0);context->PSSetShader(ShadowPixelShader.Get(),nullptr,0);
        auto* buffer=ShadowTransformBuffer.Get();context->VSSetConstantBuffers(0,1,&buffer);
        auto* drawables=camera->get_Parent()->get_OwnerCore()->get_ObjectManager()->get_Drawables3D();unsigned tile=0;
        try {
            for(unsigned index=0;index<lights.size() && index<4;++index) {
                auto* point=dynamic_cast<PointLightComponent*>(lights[index]);
                auto* spot=dynamic_cast<SpotLightComponent*>(lights[index]);if(!point && !spot) continue;
                const unsigned localTile=tile++;
                if(!lights[index]->get_ShadowsEnabled() || !get_ShadowsEnabled()) continue;
                for(unsigned face=0;face<(point?6u:1u);++face) {
                    D3D11_VIEWPORT viewport{};viewport.MaxDepth=1;
                    if(point) {
                        auto rect=Win32PointShadowLayout::Rectangle(localTile,face);
                        viewport.TopLeftX=static_cast<float>(rect[0]);viewport.TopLeftY=static_cast<float>(rect[1]);viewport.Width=viewport.Height=256;
                    } else {viewport.TopLeftX=localTile*512.0f;viewport.TopLeftY=1024;viewport.Width=viewport.Height=512;}
                    context->RSSetViewports(1,&viewport);
                    auto matrix=point?BuildPointShadowViewProjection(point,face):BuildSpotShadowViewProjection(spot);
                    ActiveShadowCasters.clear();++InkShadowDraws;
                    for(int item=0;item<drawables->Count();++item) {
                        auto* drawable=(*drawables)[item];
                        if(drawable && drawable->get_Parent() && (drawable->get_Parent()->get_LayerMask()&casterLayers)!=0)
                            DrawDirectionalShadowCaster(drawable,matrix);
                    }
                }
            }
        } catch(...) {ActiveShadowCasters.clear();context->OMSetRenderTargets(0,nullptr,nullptr);throw;}
        ActiveShadowCasters.clear();context->OMSetRenderTargets(0,nullptr,nullptr);
        if(!HasWrittenRenderSnapshot) AppendRenderDiagnosticsLine("local_shadows="+std::to_string(tile)+" spot_resolution=512 point_face_resolution=256 caster_layers="+std::to_string(casterLayers));
    }

    /// Draws one shadow-casting mesh into the active directional shadow map.
    void Win32RenderManager3D::DrawDirectionalShadowCaster(IDrawable3D* drawable, ::float4x4& lightViewProjection) {
        HELENGINE_TRACY_ZONE_N("D3D11.ShadowDraw");
        HELENGINE_TRACY_GPU_ZONE_N("D3D11.ShadowDraw");
        if (drawable == nullptr || drawable->get_Parent() == nullptr || !drawable->get_Parent()->get_IsHierarchyEnabled()) {
            return;
        }

        if (!ActiveShadowCasters.insert(drawable).second) return;

        Array<RuntimeMaterial*>* runtimeMaterials = drawable->get_Materials();

        RuntimeModel* modelBase = drawable->get_Model();
        if (modelBase == nullptr) {
            return;
        }

        if (String::Equals(modelBase->get_Id(), BuiltInPlaneModelId, StringComparison::Ordinal)) {
            return;
        }

        auto* model = static_cast<Win32RuntimeModel*>(modelBase);
        if (!model->VertexBuffer) {
            return;
        }

        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        const UINT stride = sizeof(Win32VertexPositionNormalUV);
        const UINT offset = 0;
        ID3D11Buffer* vertexBuffer = model->VertexBuffer.Get();
        context->IASetVertexBuffers(0, 1, &vertexBuffer, &stride, &offset);
        if (model->IndexBuffer && model->IndexCount > 0) {
            context->IASetIndexBuffer(model->IndexBuffer.Get(), model->IndexFormat, 0);
        }

        Entity* parent = drawable->get_Parent();
        float4 orientation = parent->get_Orientation();
        float3 scale = parent->get_Scale();
        float3 position = parent->get_Position();

        ::float4x4 world = parent->get_WorldTransformMatrix();
        ::float4x4 worldViewProjection;
        float4x4::Multiply__ref0_ref1_out2(world, lightViewProjection, worldViewProjection);
        ::float4x4 transposedWorldViewProjection;
        float4x4::Transpose__ref0_out1(worldViewProjection, transposedWorldViewProjection);

        Win32ShadowTransformConstants constants {};
        constants.WorldViewProjection = StoreMatrix(transposedWorldViewProjection);
        context->UpdateSubresource(ShadowTransformBuffer.Get(), 0, nullptr, &constants, 0, 0);

        int32_t submeshCount = ResolveRuntimeSubmeshCount(modelBase);
        for (int32_t submeshIndex = 0; submeshIndex < submeshCount; submeshIndex++) {
            RuntimeSubmesh* submesh = ResolveRuntimeSubmesh(modelBase, submeshIndex);
            RuntimeMaterial* runtimeMaterial = ResolveRuntimeMaterialForSubmesh(runtimeMaterials, submeshIndex);
            if (!ShouldMaterialCastShadows(runtimeMaterial) || !UsesTriangleTopology(submesh)) {
                continue;
            }

            int32_t startElement = ResolveRuntimeSubmeshStart(submesh);
            int32_t elementCount = ResolveRuntimeSubmeshElementCount(submesh, model);
            if (elementCount <= 0) {
                continue;
            }

            context->IASetPrimitiveTopology(ResolveDirectXTopology(submesh));
            if (model->IndexBuffer && model->IndexCount > 0) {
                context->DrawIndexed(static_cast<UINT>(elementCount), static_cast<UINT>(startElement), 0);
            } else {
                context->Draw(static_cast<UINT>(elementCount), static_cast<UINT>(startElement));
            }
        }
    }

    /// Returns whether one runtime material should contribute geometry to the directional shadow pass.
    bool Win32RenderManager3D::ShouldMaterialCastShadows(RuntimeMaterial* material) const {
        if (material == nullptr) {
            return true;
        }

        RuntimeMaterial* rootMaterial = material->ResolveRootMaterial();
        if (rootMaterial == nullptr) {
            throw new InvalidOperationException("Runtime materials must resolve to a root material before shadow rendering.");
        }

        return rootMaterial->get_CastsShadows();
    }

    /// Builds the light-space view-projection matrix used by the active directional shadow pass.
    ::float4x4 Win32RenderManager3D::BuildDirectionalShadowViewProjection(ICamera* camera, DirectionalLightComponent* light) const {
        if (camera == nullptr) {
            throw new ArgumentNullException("camera");
        } else if (light == nullptr) {
            throw new ArgumentNullException("light");
        } else if (camera->get_Parent() == nullptr) {
            throw new InvalidOperationException("Directional shadow rendering requires the camera to be attached to an entity.");
        } else if (light->get_Parent() == nullptr) {
            throw new InvalidOperationException("Directional shadow rendering requires the light to be attached to an entity.");
        }

        float3 rotatedForward = LightDirectionUtility::GetEntityForwardDirection(light->get_Parent());
        float3 lightDirection = float3::Normalize(float3(-rotatedForward.X, -rotatedForward.Y, -rotatedForward.Z));
        float shadowDistance = std::max(light->get_ShadowDistance(), MinimumDirectionalShadowDistance);
        float3 cameraForward = float4::RotateVector(float3(0.0f, 0.0f, -1.0f), camera->get_Parent()->get_Orientation());
        float3 target = camera->get_Parent()->get_Position() + (cameraForward * (shadowDistance * DirectionalShadowFocusDistanceFactor));
        float depthRange = shadowDistance * 2.0f;
        float3 lightPosition = target + (lightDirection * shadowDistance);
        float3 defaultUp(0.0f, 1.0f, 0.0f);
        float3 fallbackUp(0.0f, 0.0f, 1.0f);
        float3 up = RealMath::Abs(float3::Dot(lightDirection, defaultUp)) > 0.99f ? fallbackUp : defaultUp;

        ::float4x4 view;
        float4x4::CreateLookAt__ref0_ref1_ref2_out3(lightPosition, target, up, view);
        float halfDistance = shadowDistance * 0.5f;
        ::float4x4 projection;
        float4x4::CreateOrthographicOffCenter__out6(-halfDistance, halfDistance, -halfDistance, halfDistance, 0.1f, depthRange, projection);
        ::float4x4 worldToShadowClip;
        float4x4::Multiply__ref0_ref1_out2(view, projection, worldToShadowClip);
        return worldToShadowClip;
    }

    /// Draws one clip-space triangle with an identity transform to validate the native draw pipeline.
    void Win32RenderManager3D::DrawDebugTriangle() {
        EnsureDebugTriangleBuffer();
        RenderManager2DBridge->BindOutputEncoding();

        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        const UINT stride = sizeof(Win32VertexPositionNormalUV);
        const UINT offset = 0;
        ID3D11Buffer* vertexBuffer = DebugTriangleBuffer.Get();
        context->IASetVertexBuffers(0, 1, &vertexBuffer, &stride, &offset);

        ::float4x4 identity = float4x4::get_Identity();
        ::float4x4 transposedIdentity;
        float4x4::Transpose__ref0_out1(identity, transposedIdentity);

        Win32TransformConstants constants {};
        constants.WorldViewProjection = StoreMatrix(transposedIdentity);
        context->UpdateSubresource(TransformBuffer.Get(), 0, nullptr, &constants, 0, 0);

        context->IASetInputLayout(InputLayout.Get());
        context->VSSetShader(VertexShader.Get(), nullptr, 0);
        context->PSSetShader(PixelShader.Get(), nullptr, 0);
        context->Draw(3, 0);
    }

    /// Builds a shader resource from one packaged shader asset and material program selection.
    Win32ShaderResource Win32RenderManager3D::BuildShaderResource(ShaderMaterialAsset* materialAsset, ShaderAsset* shaderAsset) {
        if (materialAsset == nullptr) {
            throw new ArgumentNullException("materialAsset");
        }

        if (shaderAsset == nullptr) {
            throw new ArgumentNullException("shaderAsset");
        }

        if (String::IsNullOrWhiteSpace(materialAsset->VertexProgram)) {
            throw new InvalidOperationException("Material assets must define a vertex program name.");
        }

        if (String::IsNullOrWhiteSpace(materialAsset->PixelProgram)) {
            throw new InvalidOperationException("Material assets must define a pixel program name.");
        }

        if (String::IsNullOrWhiteSpace(materialAsset->Variant)) {
            throw new InvalidOperationException("Material assets must define a shader variant.");
        }

        ShaderBinaryAsset* vertexBinary = GetShaderBinary(shaderAsset, materialAsset->VertexProgram, ShaderStage::Vertex, materialAsset->Variant);
        ShaderBinaryAsset* pixelBinary = GetShaderBinary(shaderAsset, materialAsset->PixelProgram, ShaderStage::Pixel, materialAsset->Variant);
        if (vertexBinary == nullptr || pixelBinary == nullptr) {
            throw new InvalidOperationException("Material shader binaries could not be resolved.");
        }

        std::vector<std::string> semanticStorage;
        std::vector<D3D11_INPUT_ELEMENT_DESC> inputElements = BuildInputElements(shaderAsset, materialAsset->VertexProgram, materialAsset->Variant, semanticStorage);
        if (inputElements.empty()) {
            inputElements = BuildDefaultInputElements();
        }

        Win32ShaderResource shaderResource {};
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateVertexShader(vertexBinary->Bytecode->Data, static_cast<SIZE_T>(vertexBinary->Bytecode->Length), nullptr, shaderResource.VertexShader.GetAddressOf()),
            "ID3D11Device::CreateVertexShader failed for a packaged material shader.");
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreatePixelShader(pixelBinary->Bytecode->Data, static_cast<SIZE_T>(pixelBinary->Bytecode->Length), nullptr, shaderResource.PixelShader.GetAddressOf()),
            "ID3D11Device::CreatePixelShader failed for a packaged material shader.");
        ThrowIfFailed(
            Bootstrap.GetDevice()->CreateInputLayout(
                inputElements.data(),
                static_cast<UINT>(inputElements.size()),
                vertexBinary->Bytecode->Data,
                static_cast<SIZE_T>(vertexBinary->Bytecode->Length),
                shaderResource.InputLayout.GetAddressOf()),
            "ID3D11Device::CreateInputLayout failed for a packaged material shader.");
        return shaderResource;
    }

    /// Builds Direct3D input elements from the vertex signature exposed by a shader program.
    std::vector<D3D11_INPUT_ELEMENT_DESC> Win32RenderManager3D::BuildInputElements(
        ShaderAsset* shaderAsset,
        HeCppString vertexProgram,
        HeCppString variant,
        std::vector<std::string>& semanticStorage) {
        if (shaderAsset == nullptr) {
            throw new ArgumentNullException("shaderAsset");
        }

        if (String::IsNullOrWhiteSpace(vertexProgram)) {
            throw new InvalidOperationException("Vertex program name must be provided.");
        }

        if (String::IsNullOrWhiteSpace(variant)) {
            throw new InvalidOperationException("Shader variant name must be provided.");
        }

        (void)variant;

        ShaderProgramAsset* vertexProgramAsset = nullptr;
        if (shaderAsset->Programs != nullptr) {
            for (int32_t programIndex = 0; programIndex < shaderAsset->Programs->Length; programIndex++) {
                ShaderProgramAsset* candidate = (*shaderAsset->Programs)[programIndex];
                if (candidate == nullptr) {
                    continue;
                }

                if (candidate->Stage != ShaderStage::Vertex) {
                    continue;
                }

                if (!String::Equals(candidate->Name, vertexProgram, StringComparison::Ordinal)) {
                    continue;
                }

                vertexProgramAsset = candidate;
                break;
            }
        }

        if (vertexProgramAsset == nullptr || vertexProgramAsset->Inputs == nullptr || vertexProgramAsset->Inputs->Length == 0) {
            return BuildDefaultInputElements();
        }

        std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
        elements.reserve(static_cast<std::size_t>(vertexProgramAsset->Inputs->Length));
        semanticStorage.reserve(static_cast<std::size_t>(vertexProgramAsset->Inputs->Length));

        UINT byteOffset = 0;
        for (int32_t inputIndex = 0; inputIndex < vertexProgramAsset->Inputs->Length; inputIndex++) {
            ShaderVertexElementAsset* element = (*vertexProgramAsset->Inputs)[inputIndex];
            if (element == nullptr) {
                throw new InvalidOperationException("Shader program input elements contain a null entry.");
            }

            semanticStorage.push_back(element->Semantic.raw());
            D3D11_INPUT_ELEMENT_DESC inputElement {};
            inputElement.SemanticName = semanticStorage.back().c_str();
            inputElement.SemanticIndex = static_cast<UINT>(element->Index);
            inputElement.Format = ResolveVertexElementFormat(element->Format);
            inputElement.InputSlot = 0;
            inputElement.AlignedByteOffset = byteOffset;
            inputElement.InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;
            inputElement.InstanceDataStepRate = 0;
            elements.push_back(inputElement);

            switch (inputElement.Format) {
                case DXGI_FORMAT_R32_FLOAT:
                    byteOffset += 4;
                    break;
                case DXGI_FORMAT_R32G32_FLOAT:
                    byteOffset += 8;
                    break;
                case DXGI_FORMAT_R32G32B32_FLOAT:
                    byteOffset += 12;
                    break;
                case DXGI_FORMAT_R32G32B32A32_FLOAT:
                    byteOffset += 16;
                    break;
                case DXGI_FORMAT_R8G8B8A8_UNORM:
                    byteOffset += 4;
                    break;
                default:
                    throw new InvalidOperationException("Unsupported vertex element format.");
            }
        }

        return elements;
    }

    /// Resolves one shader binary for the requested shader program, stage, and variant.
    ShaderBinaryAsset* Win32RenderManager3D::GetShaderBinary(ShaderAsset* shaderAsset, HeCppString programName, ShaderStage stage, HeCppString variant) {
        if (shaderAsset == nullptr) {
            throw new ArgumentNullException("shaderAsset");
        }

        if (shaderAsset->Binaries == nullptr) {
            throw new InvalidOperationException("Shader assets must include compiled binaries.");
        }

        for (int32_t binaryIndex = 0; binaryIndex < shaderAsset->Binaries->Length; binaryIndex++) {
            ShaderBinaryAsset* binary = (*shaderAsset->Binaries)[binaryIndex];
            if (binary == nullptr) {
                continue;
            }

            if (!String::Equals(binary->TargetName, shaderAsset->TargetName, StringComparison::OrdinalIgnoreCase)) {
                continue;
            }

            if (!String::Equals(binary->ProgramName, programName, StringComparison::Ordinal)) {
                continue;
            }

            if (binary->Stage != stage) {
                continue;
            }

            if (!String::Equals(binary->Variant, variant, StringComparison::Ordinal)) {
                continue;
            }

            if (binary->Bytecode == nullptr || binary->Bytecode->Length == 0) {
                throw new InvalidOperationException("Shader binary does not include bytecode.");
            }

            return binary;
        }

        throw new InvalidOperationException("Shader binary was not found for the requested program.");
    }

    /// Resolves the DirectX input format for one shader vertex element format string.
    DXGI_FORMAT Win32RenderManager3D::ResolveVertexElementFormat(HeCppString format) const {
        if (String::Equals(format, "float", StringComparison::OrdinalIgnoreCase) ||
            String::Equals(format, "float1", StringComparison::OrdinalIgnoreCase)) {
            return DXGI_FORMAT_R32_FLOAT;
        }

        if (String::Equals(format, "float2", StringComparison::OrdinalIgnoreCase)) {
            return DXGI_FORMAT_R32G32_FLOAT;
        }

        if (String::Equals(format, "float3", StringComparison::OrdinalIgnoreCase)) {
            return DXGI_FORMAT_R32G32B32_FLOAT;
        }

        if (String::Equals(format, "float4", StringComparison::OrdinalIgnoreCase)) {
            return DXGI_FORMAT_R32G32B32A32_FLOAT;
        }

        if (String::Equals(format, "uint4", StringComparison::OrdinalIgnoreCase)) {
            return DXGI_FORMAT_R32G32B32A32_UINT;
        }

        if (String::Equals(format, "int4", StringComparison::OrdinalIgnoreCase)) {
            return DXGI_FORMAT_R32G32B32A32_SINT;
        }

        throw new InvalidOperationException(std::string("Unsupported shader vertex element format: ") + format);
    }

    /// <summary>Applies the visible material winding choice before both indexed and seam-expanded baked draws.</summary>
    void Win32RenderManager3D::ApplyMaterialRasterizer(RuntimeMaterial* material) {
        D3D11_CULL_MODE mode = D3D11_CULL_NONE;
        if(material != nullptr) {
            MaterialRenderState* renderState = material->get_RenderState();
            if(renderState == nullptr) throw new InvalidOperationException("Runtime materials require render state before drawing.");
            switch(renderState->get_CullMode()) {
                case MaterialCullMode::None: mode = D3D11_CULL_NONE; break;
                case MaterialCullMode::Front: mode = D3D11_CULL_FRONT; break;
                case MaterialCullMode::Back: mode = D3D11_CULL_BACK; break;
                default: throw new InvalidOperationException("Unsupported runtime material cull mode.");
            }
        }
        if(InkCaptureActive) {
            if(mode==D3D11_CULL_FRONT) mode=D3D11_CULL_BACK;
            else if(mode==D3D11_CULL_BACK) mode=D3D11_CULL_FRONT;
        }
        MaterialRasterizers.Bind(Bootstrap.GetDeviceContext(), mode, (!ActiveRenderTarget && OutputBootstrap->GetSampleCount() == 4));
    }

    /// <summary>Binds fixed-function scene output using the existing material render-state contract.</summary>
    void Win32RenderManager3D::ApplyMaterialOutput(RuntimeMaterial* material) {
        bool alphaBlend=false;bool depthTest=true;bool depthWrite=true;
        if(material!=nullptr) {
            MaterialRenderState* state=material->get_RenderState();
            if(state==nullptr) throw new InvalidOperationException("Runtime materials require render state before drawing.");
            switch(state->get_BlendMode()) {
                case MaterialBlendMode::Opaque: break;
                case MaterialBlendMode::AlphaBlend: alphaBlend=true;break;
                default: throw new InvalidOperationException("Unsupported runtime material blend mode.");
            }
            depthTest=state->get_DepthTestEnabled();depthWrite=state->get_DepthWriteEnabled();
        }
        MaterialOutputs.Bind(Bootstrap.GetDeviceContext(),alphaBlend,depthTest,depthWrite,ActiveToonPass!=nullptr,
            ActiveToonPass==nullptr || ActiveToonPass->WritesAuxiliaryContours(material));
        if(DepthOccluderActive) {
            MaterialOutputs.Bind(Bootstrap.GetDeviceContext(),false,true,true,false,true);
            Bootstrap.GetDeviceContext()->OMSetBlendState(DepthOccluderBlend.Get(),nullptr,0xFFFFFFFFu);
            // Registered occluders are opaque: rasterize depth without running their material pixel shader.
            Bootstrap.GetDeviceContext()->PSSetShader(nullptr,nullptr,0);
        }
    }

    /// Applies the shader and resource bindings for one runtime material.
    void Win32RenderManager3D::ApplyMaterial(RuntimeMaterial* material, bool bindShader) {
        HELENGINE_TRACY_DETAIL_CPU("Material.Apply");
        if (material == nullptr) {
            throw new ArgumentNullException("material");
        }

        RuntimeMaterial* rootMaterial = material->ResolveRootMaterial();
        if (rootMaterial == nullptr) {
            throw new InvalidOperationException("Runtime materials must resolve to a root material.");
        }

        std::string materialId = rootMaterial->get_Id().raw();
        if (materialId.empty()) {
            throw new InvalidOperationException("Runtime materials must have an identifier before rendering.");
        }

        if (!HasWrittenRenderSnapshot) {
            AppendRenderDiagnosticsLine("3d.material_id=" + materialId);
        }

        auto shaderResourceIt = MaterialShaderResources.find(materialId);
        if (shaderResourceIt == MaterialShaderResources.end() || shaderResourceIt->second == nullptr) {
            throw new InvalidOperationException(std::string("No shader resource was cached for runtime material '") + materialId + std::string("'."));
        }

        if (!HasWrittenRenderSnapshot) {
            AppendRenderDiagnosticsLine("3d.material_path=packaged_shader");
        }

        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        Win32ShaderResource* shaderResource = shaderResourceIt->second.get();
        // Camera-owned geometry and motion passes supply their final shaders before drawing.
        // Resource bindings and validation remain identical for both ownership paths.
        if (bindShader) {
            HELENGINE_TRACY_DETAIL_CPU("Material.BindShader");
            context->IASetInputLayout(shaderResource->InputLayout.Get());
            context->VSSetShader(shaderResource->VertexShader.Get(), nullptr, 0);
            context->PSSetShader(shaderResource->PixelShader.Get(), nullptr, 0);
        }

        ID3D11Buffer* transformBuffer = TransformBuffer.Get();
        context->VSSetConstantBuffers(0, 1, &transformBuffer);
        context->PSSetConstantBuffers(0, 1, &transformBuffer);

        ShaderRuntimeMaterial* shaderRuntimeMaterial = RequireShaderRuntimeMaterial(material);
        MaterialLayout* layout = shaderRuntimeMaterial->get_Layout();
        MaterialPropertyBlock* properties = shaderRuntimeMaterial->get_Properties();
        if (!HasWrittenRenderSnapshot) {
            const int32_t textureBindingCount = layout != nullptr && layout->get_TextureBindings() != nullptr
                ? layout->get_TextureBindings()->get_Length()
                : 0;
            const int32_t constantBufferBindingCount = layout != nullptr && layout->get_ConstantBufferBindings() != nullptr
                ? layout->get_ConstantBufferBindings()->get_Length()
                : 0;
            AppendRenderDiagnosticsLine(
                "3d.material_layout material_id=" + materialId
                + " texture_bindings=" + std::to_string(textureBindingCount)
                + " constant_buffer_bindings=" + std::to_string(constantBufferBindingCount)
                + " has_properties=" + std::to_string(properties != nullptr ? 1 : 0));
        }
        if (layout != nullptr) {
            const auto& prepared=GetPreparedMaterial(shaderRuntimeMaterial);
            BindMaterialConstantBuffers(prepared);
            // Native painting/layer shaders own b13; do not inherit the prior UI or another camera's output mode.
            if(materialId=="helengine.painting.face" || materialId=="helengine.texture.layer") RenderManager2DBridge->BindOutputEncoding();
            auto* textureBindings = layout->get_TextureBindings();
            if (textureBindings != nullptr && textureBindings->get_Length() > 0) {
                BindMaterialTextures(prepared,(materialId=="helengine.painting.face" || materialId=="helengine.texture.layer"), material->get_TextureSampling());
            } else {
                ID3D11ShaderResourceView* nullResourceView = nullptr;
                context->PSSetShaderResources(0, 1, &nullResourceView);
                ID3D11SamplerState* nullSampler = nullptr;
                context->PSSetSamplers(0, 1, &nullSampler);
            }
        }
    }

    /// Binds already uploaded immutable constants or clears explicit missing bindings, leaving frame/object slots untouched.
    void Win32RenderManager3D::BindMaterialConstantBuffers(const DirectX11PreparedMaterial& material) {
        HELENGINE_TRACY_DETAIL_CPU("Material.BindConstants");
        auto* context=Bootstrap.GetDeviceContext();
        for(const auto& binding:material.Constants) {
            ID3D11Buffer* buffer=binding.Buffer?binding.Buffer->Get():nullptr;
            context->VSSetConstantBuffers(static_cast<UINT>(binding.Slot),1,&buffer);
            context->PSSetConstantBuffers(static_cast<UINT>(binding.Slot),1,&buffer);
        }
    }

    /// Resolves authored values only on a cache miss and keeps GPU-content ownership transactional across failures.
    const DirectX11PreparedMaterial& Win32RenderManager3D::GetPreparedMaterial(ShaderRuntimeMaterial* material) {
        if(const auto* retained=PreparedMaterials.Read(material))return *retained;
        HELENGINE_TRACY_DETAIL_CPU("Material.CacheMiss");
        auto* layout=material->get_Layout();
        if(!layout || !material->get_Properties())throw std::invalid_argument("Cannot prepare a disposed Windows material.");
        try {
            DirectX11PreparedMaterial replacement;
            auto* constants=layout->get_ConstantBufferBindings();
            if(constants) for(int32_t index=0;index<constants->get_Length();++index) {
                auto* binding=constants->get_Item(index);
                if (!binding) continue;
                const auto bindingName = binding->get_Name();
                if (IsEngineManagedConstantBufferBinding(bindingName)) {
                    if (!HasWrittenRenderSnapshot) {
                        AppendRenderDiagnosticsLine("3d.material_cb skip_engine_managed name=" + bindingName
                            + " slot=" + std::to_string(binding->get_Slot()));
                    }
                    continue;
                }
                Array<uint8_t>* resolved=nullptr;
                const bool assigned=material->TryResolveConstantBufferData__out1(binding->get_Name(),resolved);
                std::unique_ptr<Array<uint8_t>> data(resolved);
                DirectX11PreparedMaterial::Constant value{binding->get_Slot(),{}};
                if (assigned && data && data->Length > 0) {
                    if(value.Slot==3 && data->Length==16){std::memcpy(replacement.StaticBaseColor,data->Data,16);replacement.HasStaticBaseColor=true;}
                    value.Buffer = GetOrCreateMaterialConstantBuffer(value.Slot, {data->Data, static_cast<size_t>(data->Length)});
                    if (!HasWrittenRenderSnapshot) {
                        AppendRenderDiagnosticsLine("3d.material_cb bind name=" + bindingName
                            + " slot=" + std::to_string(value.Slot) + " size=" + std::to_string(data->Length));
                    }
                } else if (!HasWrittenRenderSnapshot) {
                    AppendRenderDiagnosticsLine("3d.material_cb missing name=" + bindingName
                        + " slot=" + std::to_string(value.Slot));
                }
                replacement.Constants.push_back(std::move(value));
            }
            auto* textures=layout->get_TextureBindings();
            if(textures) for(int32_t index=0;index<textures->get_Length();++index) {
                auto* binding=textures->get_Item(index);
                if(!binding || IsEngineManagedTextureBinding(binding->get_Name()))continue;
                const auto name=binding->get_Name();bool diffuse=false;
#if __has_include("StandardMaterialTextureBindingDefaults.hpp")
                diffuse=String::Equals(name,StandardMaterialTextureBindingDefaults::DiffuseTextureBindingName(),StringComparison::Ordinal);
#endif
                replacement.Textures.push_back({name.raw(),binding->get_Slot(),ResolveDirectX11TextureBindingSlot(binding->get_Slot()),ResolveMaterialTexture(material,name),diffuse});
            }
            const auto& result=PreparedMaterials.Publish(material,std::move(replacement));
            LiveMaterialConstantBufferBytes=MaterialConstantBuffers.GetRetainedBytes();
            return result;
        } catch(...) {
            LiveMaterialConstantBufferBytes=MaterialConstantBuffers.GetRetainedBytes();throw;
        }
    }

    /// Resolves one runtime texture for the requested material binding name after applying parent-material inheritance.
    RuntimeTexture* Win32RenderManager3D::ResolveMaterialTexture(ShaderRuntimeMaterial* material, HeCppString bindingName) {
        if (material == nullptr) {
            throw new ArgumentNullException("material");
        }

        if (String::IsNullOrWhiteSpace(bindingName)) {
            return nullptr;
        }

        MaterialLayout* layout = material->get_Layout();
        MaterialPropertyBlock* properties = material->get_Properties();
        if (layout != nullptr && properties != nullptr) {
            int32_t bindingIndex = layout->FindTextureBindingIndex(bindingName);
            if (bindingIndex >= 0) {
                RuntimeTexture* runtimeTexture = properties->GetTexture(bindingIndex);
                if (runtimeTexture != nullptr) {
                    return runtimeTexture;
                }
            }
        }

        RuntimeMaterial* parentMaterial = material->get_ParentMaterial();
        ShaderRuntimeMaterial* parentShaderMaterial = dynamic_cast<ShaderRuntimeMaterial*>(parentMaterial);
        if (parentShaderMaterial != nullptr) {
            return ResolveMaterialTexture(parentShaderMaterial, bindingName);
        }

        return nullptr;
    }

    /// Binds the resolved runtime material textures to the pixel shader slots consumed by the Windows forward path.
    void Win32RenderManager3D::BindMaterialTextures(const DirectX11PreparedMaterial& material,bool painting,MaterialTextureSampling sampling) {
        HELENGINE_TRACY_DETAIL_CPU("Material.BindTextures");
        auto* context=Bootstrap.GetDeviceContext();
        DirectX11MaterialTextureBatch batch;
#if __has_include("StandardMaterialTextureBindingDefaults.hpp")
        RuntimeTexture* pixelTexture=RenderManager2DBridge->get_PixelTexture();
#endif
        for(const auto& binding:material.Textures) {
            if(binding.Slot<0)continue;
            RuntimeTexture* texture=binding.Value;
#if __has_include("StandardMaterialTextureBindingDefaults.hpp")
            if(!texture && binding.DiffuseFallback)texture=pixelTexture;
#endif
            auto* resourceView=ResolveTextureResourceView(texture);
#if __has_include("StandardMaterialTextureBindingDefaults.hpp")
            if(!resourceView && texture==pixelTexture && pixelTexture){EnsureWhiteTextureFallbackResource();resourceView=WhiteTextureFallbackShaderResourceView.Get();}
#endif
            ID3D11SamplerState* sampler=resourceView?(painting?PaintingSamplerState.Get():TextureSamplerState.Get()):nullptr;
            if(resourceView && sampling!=MaterialTextureSampling::Default) {
                const bool repeat=sampling==MaterialTextureSampling::RepeatAnisotropic16;
                auto& selected=repeat?RepeatAnisotropicSampler:ClampAnisotropicSampler;
                if(!selected) {
                    D3D11_SAMPLER_DESC desc{};desc.Filter=D3D11_FILTER_ANISOTROPIC;desc.MaxAnisotropy=16;
                    desc.AddressU=desc.AddressV=desc.AddressW=repeat?D3D11_TEXTURE_ADDRESS_WRAP:D3D11_TEXTURE_ADDRESS_CLAMP;
                    desc.ComparisonFunc=D3D11_COMPARISON_NEVER;desc.MaxLOD=D3D11_FLOAT32_MAX;
                    ThrowIfFailed(Bootstrap.GetDevice()->CreateSamplerState(&desc,&selected),"Create anisotropic layer sampler");
                }
                sampler=selected.Get();
            }
            batch.Set(binding.Slot, resourceView, sampler);
            if(!HasWrittenRenderSnapshot)AppendRenderDiagnosticsLine("3d.material_tex "+std::string(resourceView?"bind":"clear")+" name="+binding.Name+" unified_slot="+std::to_string(binding.UnifiedSlot)+" shader_slot="+std::to_string(binding.Slot));
        }
        batch.Apply(context);
    }

    /// Resolves an uploaded shader resource view for one runtime texture.
    ID3D11ShaderResourceView* Win32RenderManager3D::ResolveTextureResourceView(RuntimeTexture* texture) const {
        if (texture == nullptr) {
            return nullptr;
        }

        const std::string& textureId = texture->get_Id().raw();
        if (textureId.empty()) {
            return nullptr;
        }

        auto resource = TextureResources.find(textureId);
        if (resource == TextureResources.end() || resource->second == nullptr) {
            return nullptr;
        }

        return resource->second->ShaderResourceView.Get();
    }

    /// Shares exact immutable material contents across shader slots and uploads only new payloads.
    std::shared_ptr<const Microsoft::WRL::ComPtr<ID3D11Buffer>> Win32RenderManager3D::GetOrCreateMaterialConstantBuffer(int32_t slot,std::span<const uint8_t> data) {
        if(slot<0)throw new ArgumentOutOfRangeException("slot","Constant-buffer slot cannot be negative.");
        bool created = false;
        auto resource=MaterialConstantBuffers.Get(data,[this,data,&created] {
            D3D11_BUFFER_DESC description{};description.ByteWidth=static_cast<UINT>(data.size());description.Usage=D3D11_USAGE_IMMUTABLE;description.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA initial{};initial.pSysMem=data.data();
            Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
            HELENGINE_TRACY_DETAIL_CPU("Resource.CreateConstantBuffer/bytes=" + std::to_string(data.size()));
            ThrowIfFailed(Bootstrap.GetDevice()->CreateBuffer(&description,&initial,buffer.GetAddressOf()),"ID3D11Device::CreateBuffer failed for an immutable Windows material constant buffer.");
            created = true;
            return buffer;
        });
        LiveMaterialConstantBufferBytes=MaterialConstantBuffers.GetRetainedBytes();
        if (created) {
            RuntimeRenderDiagnostics::WriteHostEvent(
                "material-constant-buffer",
                "slot=" + std::to_string(slot)
                    + " size_in_bytes=" + std::to_string(data.size())
                    + " live_material_constant_buffers=" + std::to_string(MaterialConstantBuffers.GetCount())
                    + " live_material_constant_buffer_bytes=" + std::to_string(LiveMaterialConstantBufferBytes));
        }
        return resource;
    }

    /// Returns whether one constant-buffer binding is owned by the renderer instead of material-authored property data.
    bool Win32RenderManager3D::IsEngineManagedConstantBufferBinding(HeCppString bindingName) {
        return bindingName == "TransformBuffer"
            || bindingName == "GlobalIlluminationBuffer"
            || bindingName == "ForwardLightBuffer"
            || bindingName == "ShadowBuffer";
    }

    /// Returns whether one texture binding is owned by the renderer instead of material-authored property data.
    bool Win32RenderManager3D::IsEngineManagedTextureBinding(HeCppString bindingName) {
        return bindingName == ShadowAtlasTextureBindingName
            || bindingName == "GlobalIlluminationAtlas"
            || bindingName == PointShadowTextureBindingName0
            || bindingName == PointShadowTextureBindingName1
            || bindingName == PointShadowTextureBindingName2
            || bindingName == PointShadowTextureBindingName3;
    }

    /// Resolves one unified material texture slot back to the native DirectX11 register index.
    int32_t Win32RenderManager3D::ResolveDirectX11TextureBindingSlot(int32_t unifiedSlot) {
        if (unifiedSlot >= MaterialTextureUnifiedSlotShift) {
            return unifiedSlot - MaterialTextureUnifiedSlotShift;
        }

        return unifiedSlot;
    }

    /// Clears the back buffer to a solid fallback color when nothing else renders.
    void Win32RenderManager3D::ClearBackBuffer(float red, float green, float blue, float alpha) {
        if(!ActiveRenderTarget && OutputBootstrap->IsHdrOutput()) {red=DirectX11OutputColorState::DecodeSrgb(red);green=DirectX11OutputColorState::DecodeSrgb(green);blue=DirectX11OutputColorState::DecodeSrgb(blue);}
        ID3D11RenderTargetView* renderTargetView = ActiveRenderTarget ? ActiveRenderTarget->TargetView.Get() : OutputBootstrap->GetRenderTargetView();
        ID3D11DepthStencilView* depthStencilView = ActiveRenderTarget ? ActiveRenderTarget->DepthView.Get() : OutputBootstrap->GetDepthStencilView();
        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();

        const float clearColor[] = { red, green, blue, alpha };
        context->OMSetRenderTargets(1, &renderTargetView, depthStencilView);
        if (ActiveRenderTarget || AlphaMode == Win32RenderAlphaMode::Premultiplied) {
            float4 premultipliedClearColor = ResolvePremultipliedClearColor(float4(red, green, blue, alpha));
            const float premultipliedClearColorValues[] = { premultipliedClearColor.X.ToSingle(), premultipliedClearColor.Y.ToSingle(), premultipliedClearColor.Z.ToSingle(), premultipliedClearColor.W.ToSingle() };
            context->ClearRenderTargetView(renderTargetView, premultipliedClearColorValues);
        } else {
            context->ClearRenderTargetView(renderTargetView, clearColor);
        }
        if (depthStencilView != nullptr) {
            context->ClearDepthStencilView(depthStencilView, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
        }

        D3D11_VIEWPORT viewport {};
        viewport.TopLeftX = 0.0f;
        viewport.TopLeftY = 0.0f;
        viewport.Width = static_cast<float>(OutputBootstrap->GetWidth());
        viewport.Height = static_cast<float>(OutputBootstrap->GetHeight());
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        context->RSSetViewports(1, &viewport);
    }

    /// Resolves the color a Premultiplied-mode clear writes: fully transparent (0,0,0,0) for the transparent overlay
    /// background, otherwise the requested straight color premultiplied as (r*a, g*a, b*a, a).
    float4 Win32RenderManager3D::ResolvePremultipliedClearColor(float4 color) const {
        if (OverlayBackground == Win32OverlayBackground::Transparent) {
            return float4(0.0f, 0.0f, 0.0f, 0.0f);
        }

        double alpha = static_cast<double>(color.W);
        return float4(
            static_cast<float>(static_cast<double>(color.X) * alpha),
            static_cast<float>(static_cast<double>(color.Y) * alpha),
            static_cast<float>(static_cast<double>(color.Z) * alpha),
            color.W);
    }

    /// Creates the native 2D bridge for one DirectX11 bootstrap.
    Win32RenderManager2D::Win32RenderManager2D(DirectX11Bootstrap& bootstrap)
        : Bootstrap(bootstrap)
        , OutputBootstrap(&bootstrap) {
        ShaderCompilation=std::make_unique<DirectX11ShaderCompilation>(std::vector<DirectX11ShaderRequest>{
            {QuadVertexShaderSource,"EngineQuad","VSMain","vs_4_0",0,{}},
            {QuadPixelShaderSource,"EngineQuad","PSMain","ps_4_0",0,{}},
            {QuadPixelShaderSource,"EngineFont","FontClearTypePS","ps_4_0",0,{}},
            {QuadPixelShaderSource,"EngineFont","FontGrayscalePS","ps_4_0",0,{}},
            {RoundedRectVertexShaderSource,"EngineRoundedRect","VSMain","vs_4_0",0,{}},
            {RoundedRectPixelShaderSource,"EngineRoundedRect","PSMain","ps_4_0",0,{}}
        });
#if __has_include("RenderCommandListBuilder2D.hpp")
        CommandListBuilder = std::make_unique<RenderCommandListBuilder2D>();
#if __has_include("ISystemTextBackend.hpp")
        SystemText = std::make_unique<Win32SystemTextBackend>(*this);
        set_SystemTextBackend(SystemText.get());
        CommandListBuilder->set_SystemTextBackend(SystemText.get());
#endif
#if defined(TRACY_ENABLE) && __has_include("IRuntimeCpuProfileSink.hpp")
        CommandListBuilder->SetCpuProfileSink(GetWindowsCpuProfileSink());
#endif
#endif
    }

    /// Applies the back-buffer alpha mode once at startup, before the first 2D pass. Straight keeps today's
    /// AlphaBlendState binds; Premultiplied binds PremultipliedDestinationBlendState at the same sites.
    void Win32RenderManager2D::ConfigureAlphaMode(Win32RenderAlphaMode alphaMode) {
        if (IsAlphaModeConfigured) {
            throw std::logic_error("The Windows 2D render bridge alpha mode is applied once at startup and cannot be changed.");
        }

        AlphaMode = alphaMode;
        IsAlphaModeConfigured = true;
    }

    /// Binds the premultiplied-destination src-over blend state (color SRC_ALPHA/INV_SRC_ALPHA, alpha
    /// ONE/INV_SRC_ALPHA) for the 3D pass of one camera in Premultiplied mode, creating the 2D pipeline state first
    /// when the 2D pass has not run yet. The shader's straight-alpha output is composited over the premultiplied back
    /// buffer, so the result is valid premultiplied alpha for any material alpha.
    void Win32RenderManager2D::BindPremultipliedDestinationBlendState() {
        if (!ActiveRenderTarget && AlphaMode != Win32RenderAlphaMode::Premultiplied) {
            throw std::logic_error("Premultiplied destination blending requires an offscreen target or a premultiplied output.");
        }

        EnsureBlendStates();
        Bootstrap.GetDeviceContext()->OMSetBlendState(PremultipliedDestinationBlendState.Get(), nullptr, 0xFFFFFFFFu);
    }

    /// Returns immediately while backend HLSL jobs are pending, then creates the immutable 2D resources once.
    bool Win32RenderManager2D::EnsurePipelineState() {
        if(PipelineFailure) std::rethrow_exception(PipelineFailure);
        if(PipelinePrepared) return true;
        if(!ShaderCompilation) throw std::logic_error("Cannot prepare a disposed 2D renderer.");
        try {
            DirectX11ShaderCompilation::Bytecodes bytecodes;
            if(!ShaderCompilation->TryGetBytecodes(bytecodes)) return false;
            ID3D11Device* device=Bootstrap.GetDevice();
            if(!device) throw std::runtime_error("DirectX11 device must exist before initializing the native 2D bridge.");
            const auto& vertexShaderBytecode=bytecodes[0];
            const auto& pixelShaderBytecode=bytecodes[1];
            ThrowIfFailed(
                device->CreateVertexShader(
                    vertexShaderBytecode->GetBufferPointer(),
                    vertexShaderBytecode->GetBufferSize(),
                    nullptr,
                    QuadVertexShader.GetAddressOf()),
                "ID3D11Device::CreateVertexShader failed for the Windows 2D vertex shader.");

            ThrowIfFailed(
                device->CreatePixelShader(
                    pixelShaderBytecode->GetBufferPointer(),
                    pixelShaderBytecode->GetBufferSize(),
                    nullptr,
                    QuadPixelShader.GetAddressOf()),
                "ID3D11Device::CreatePixelShader failed for the Windows 2D pixel shader.");

            for(std::size_t index=2;index<4;++index) {
                const auto& fontBytecode=bytecodes[index];
                auto** address=index==2 ? FontClearTypePixelShader.GetAddressOf() : FontGrayscalePixelShader.GetAddressOf();
                ThrowIfFailed(device->CreatePixelShader(fontBytecode->GetBufferPointer(),fontBytecode->GetBufferSize(),nullptr,address),
                    "Create Windows font pixel shader failed.");
            }
            const auto& roundedRectVertexShaderBytecode=bytecodes[4];
            const auto& roundedRectPixelShaderBytecode=bytecodes[5];
            ThrowIfFailed(
                device->CreateVertexShader(
                    roundedRectVertexShaderBytecode->GetBufferPointer(),
                    roundedRectVertexShaderBytecode->GetBufferSize(),
                    nullptr,
                    RoundedRectVertexShader.GetAddressOf()),
                "ID3D11Device::CreateVertexShader failed for the Windows rounded-rect vertex shader.");

            ThrowIfFailed(
                device->CreatePixelShader(
                    roundedRectPixelShaderBytecode->GetBufferPointer(),
                    roundedRectPixelShaderBytecode->GetBufferSize(),
                    nullptr,
                    RoundedRectPixelShader.GetAddressOf()),
                "ID3D11Device::CreatePixelShader failed for the Windows rounded-rect pixel shader.");

            const D3D11_INPUT_ELEMENT_DESC inputElements[] = {
                { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0 }
            };

            ThrowIfFailed(
                device->CreateInputLayout(
                    inputElements,
                    static_cast<UINT>(std::size(inputElements)),
                    vertexShaderBytecode->GetBufferPointer(),
                    vertexShaderBytecode->GetBufferSize(),
                    QuadInputLayout.GetAddressOf()),
                "ID3D11Device::CreateInputLayout failed for the Windows 2D quad pipeline.");

            D3D11_BUFFER_DESC vertexBufferDescription {};
            vertexBufferDescription.ByteWidth = static_cast<UINT>(sizeof(Win32QuadVertex) * QuadVertexBufferVertexCapacity);
            vertexBufferDescription.Usage = D3D11_USAGE_DYNAMIC;
            vertexBufferDescription.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            vertexBufferDescription.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

            ThrowIfFailed(
                device->CreateBuffer(&vertexBufferDescription, nullptr, QuadVertexBuffer.GetAddressOf()),
                "ID3D11Device::CreateBuffer failed for the Windows 2D quad vertex buffer.");
            QuadVertexCapacity = QuadVertexBufferVertexCapacity;
            QuadVertexCursor = 0;

            D3D11_BUFFER_DESC roundedRectConstantBufferDescription {};
            roundedRectConstantBufferDescription.ByteWidth = static_cast<UINT>(sizeof(Win32RoundedRectShaderConstants));
            roundedRectConstantBufferDescription.Usage = D3D11_USAGE_DEFAULT;
            roundedRectConstantBufferDescription.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

            ThrowIfFailed(
                device->CreateBuffer(&roundedRectConstantBufferDescription, nullptr, RoundedRectConstantBuffer.GetAddressOf()),
                "ID3D11Device::CreateBuffer failed for the Windows rounded-rect constant buffer.");

            D3D11_SAMPLER_DESC samplerDescription {};
            samplerDescription.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            samplerDescription.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
            samplerDescription.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
            samplerDescription.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            samplerDescription.ComparisonFunc = D3D11_COMPARISON_NEVER;
            samplerDescription.MinLOD = 0.0f;
            samplerDescription.MaxLOD = D3D11_FLOAT32_MAX;

            ThrowIfFailed(
                device->CreateSamplerState(&samplerDescription, TextureSamplerState.GetAddressOf()),
                "ID3D11Device::CreateSamplerState failed for the Windows 2D sampler state.");

            EnsureBlendStates();

            D3D11_RASTERIZER_DESC rasterizerDescription {};
            rasterizerDescription.FillMode = D3D11_FILL_SOLID;
            rasterizerDescription.CullMode = D3D11_CULL_NONE;
            rasterizerDescription.DepthClipEnable = FALSE;
            rasterizerDescription.ScissorEnable = TRUE;

            ThrowIfFailed(
                device->CreateRasterizerState(&rasterizerDescription, RasterizerState.GetAddressOf()),
                "ID3D11Device::CreateRasterizerState failed for the Windows 2D rasterizer state.");
            rasterizerDescription.MultisampleEnable = TRUE;
            ThrowIfFailed(device->CreateRasterizerState(&rasterizerDescription, MultisampleRasterizerState.GetAddressOf()),
                "Create multisampled Windows 2D rasterizer state failed.");

            D3D11_DEPTH_STENCIL_DESC depthStencilDescription {};
            depthStencilDescription.DepthEnable = FALSE;
            depthStencilDescription.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            depthStencilDescription.DepthFunc = D3D11_COMPARISON_ALWAYS;

            ThrowIfFailed(
                device->CreateDepthStencilState(&depthStencilDescription, DepthStencilState.GetAddressOf()),
                "ID3D11Device::CreateDepthStencilState failed for the Windows 2D depth state.");

            const uint32_t whitePixel = 0xFFFFFFFFu;
            D3D11_TEXTURE2D_DESC whiteTextureDescription {};
            whiteTextureDescription.Width = 1;
            whiteTextureDescription.Height = 1;
            whiteTextureDescription.MipLevels = 1;
            whiteTextureDescription.ArraySize = 1;
            whiteTextureDescription.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            whiteTextureDescription.SampleDesc.Count = 1;
            whiteTextureDescription.Usage = D3D11_USAGE_DEFAULT;
            whiteTextureDescription.BindFlags = D3D11_BIND_SHADER_RESOURCE;

            D3D11_SUBRESOURCE_DATA whiteTextureData {};
            whiteTextureData.pSysMem = &whitePixel;
            whiteTextureData.SysMemPitch = sizeof(uint32_t);

            ThrowIfFailed(
                device->CreateTexture2D(&whiteTextureDescription, &whiteTextureData, WhiteTexture.GetAddressOf()),
                "ID3D11Device::CreateTexture2D failed for the Windows 2D white texture.");

            D3D11_SHADER_RESOURCE_VIEW_DESC whiteResourceViewDescription {};
            whiteResourceViewDescription.Format = whiteTextureDescription.Format;
            whiteResourceViewDescription.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            whiteResourceViewDescription.Texture2D.MostDetailedMip = 0;
            whiteResourceViewDescription.Texture2D.MipLevels = 1;

            ThrowIfFailed(
                device->CreateShaderResourceView(WhiteTexture.Get(), &whiteResourceViewDescription, WhiteShaderResourceView.GetAddressOf()),
                "ID3D11Device::CreateShaderResourceView failed for the Windows 2D white texture.");
            PipelinePrepared=true;
            ShaderCompilation.reset();
            return true;
        } catch(...) { PipelineFailure=std::current_exception(); throw; }
    }

    /// Creates shader-independent composition states so ready 3D rendering does not depend on 2D compilation.
    void Win32RenderManager2D::EnsureBlendStates() {
        if(BlendFailure) std::rethrow_exception(BlendFailure);
        if(AlphaBlendState && FontClearTypeBlendState && PremultipliedDestinationBlendState) return;
        try {
            ID3D11Device* device=Bootstrap.GetDevice();
            D3D11_BLEND_DESC blendDescription {};
            blendDescription.RenderTarget[0].BlendEnable = TRUE;
            blendDescription.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
            blendDescription.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            blendDescription.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            blendDescription.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
            blendDescription.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
            blendDescription.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            blendDescription.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

            ThrowIfFailed(
                device->CreateBlendState(&blendDescription, AlphaBlendState.GetAddressOf()),
                "ID3D11Device::CreateBlendState failed for the Windows 2D alpha blend state.");

            D3D11_BLEND_DESC fontBlendDescription = blendDescription;
            fontBlendDescription.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
            fontBlendDescription.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC1_COLOR;
            fontBlendDescription.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC1_ALPHA;
            ThrowIfFailed(
                device->CreateBlendState(&fontBlendDescription, FontClearTypeBlendState.GetAddressOf()),
                "ID3D11Device::CreateBlendState failed for the Windows ClearType blend state.");

            D3D11_BLEND_DESC premultipliedDestinationBlendDescription {};
            premultipliedDestinationBlendDescription.RenderTarget[0].BlendEnable = TRUE;
            premultipliedDestinationBlendDescription.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
            premultipliedDestinationBlendDescription.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            premultipliedDestinationBlendDescription.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            premultipliedDestinationBlendDescription.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
            premultipliedDestinationBlendDescription.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
            premultipliedDestinationBlendDescription.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            premultipliedDestinationBlendDescription.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

            ThrowIfFailed(
                device->CreateBlendState(&premultipliedDestinationBlendDescription, PremultipliedDestinationBlendState.GetAddressOf()),
                "ID3D11Device::CreateBlendState failed for the Windows 2D premultiplied-destination blend state.");

        } catch(...) { BlendFailure=std::current_exception(); throw; }
    }

    /// Resolves one camera viewport against the current swap-chain size.
    D3D11_VIEWPORT Win32RenderManager2D::ResolveViewport(ICamera* camera) const {
        if (camera == nullptr) {
            throw new ArgumentNullException("camera");
        }

        const float4 rawViewport = camera->get_Viewport();
        float offsetX = rawViewport.X.ToSingle();
        float offsetY = rawViewport.Y.ToSingle();
        float width = rawViewport.Z.ToSingle();
        float height = rawViewport.W.ToSingle();

        if (width <= 1.0f && height <= 1.0f && width > 0.0f && height > 0.0f) {
            offsetX *= static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Width() : OutputBootstrap->GetWidth()));
            offsetY *= static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Height() : OutputBootstrap->GetHeight()));
            width *= static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Width() : OutputBootstrap->GetWidth()));
            height *= static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Height() : OutputBootstrap->GetHeight()));
        }

        if (width <= 0.0f || height <= 0.0f) {
            offsetX = 0.0f;
            offsetY = 0.0f;
            width = static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Width() : OutputBootstrap->GetWidth()));
            height = static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Height() : OutputBootstrap->GetHeight()));
        }

        D3D11_VIEWPORT viewport {};
        viewport.TopLeftX = offsetX;
        viewport.TopLeftY = offsetY;
        viewport.Width = width;
        viewport.Height = height;
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        return viewport;
    }

    /// Resolves an uploaded shader resource view for one runtime texture.
    ID3D11ShaderResourceView* Win32RenderManager2D::ResolveTextureResourceView(RuntimeTexture* texture) const {
        if (texture == nullptr) {
            return nullptr;
        }

        auto owner = RuntimeTextureResourceOwners.find(texture);
        if (owner == RuntimeTextureResourceOwners.end() || owner->second == nullptr) {
            return nullptr;
        }

        return owner->second->ShaderResourceView.Get();
    }

    /// Skips a pending quad/font pipeline before changing context state; otherwise prepares the actual draw.
    bool Win32RenderManager2D::PrepareTexturedQuadDraw(ID3D11ShaderResourceView* textureView, bool rgbFontCoverage, bool allowClearType, bool premultipliedSource, bool linearSource) {
        if(!EnsurePipelineState()) return false;
        BindOutputEncoding(premultipliedSource,linearSource);

        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        ID3D11RenderTargetView* renderTargetView = ActiveRenderTarget ? ActiveRenderTarget->TargetView.Get() : OutputBootstrap->GetRenderTargetView();
        ID3D11DepthStencilView* depthStencilView = ActiveRenderTarget ? ActiveRenderTarget->DepthView.Get() : OutputBootstrap->GetDepthStencilView();
        context->OMSetRenderTargets(1, &renderTargetView, depthStencilView);
        context->RSSetViewports(1, &CurrentViewport);
        context->RSSetState((!ActiveRenderTarget && OutputBootstrap->GetSampleCount() == 4) ? MultisampleRasterizerState.Get() : RasterizerState.Get());
        ApplyScissorRect();
        context->OMSetDepthStencilState(DepthStencilState.Get(), 0);

        const float blendFactor[] = { 0.0f, 0.0f, 0.0f, 0.0f };
        if (ActiveRenderTarget || AlphaMode == Win32RenderAlphaMode::Premultiplied) {
            context->OMSetBlendState(PremultipliedDestinationBlendState.Get(), blendFactor, 0xFFFFFFFFu);
        } else {
            context->OMSetBlendState(AlphaBlendState.Get(), blendFactor, 0xFFFFFFFFu);
        }
        if (rgbFontCoverage && allowClearType && !ActiveRenderTarget && AlphaMode == Win32RenderAlphaMode::Straight) {
            context->OMSetBlendState(FontClearTypeBlendState.Get(), blendFactor, 0xFFFFFFFFu);
        }
        context->IASetInputLayout(QuadInputLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        const UINT stride = sizeof(Win32QuadVertex);
        const UINT offset = 0;
        ID3D11Buffer* quadVertexBuffer = QuadVertexBuffer.Get();
        context->IASetVertexBuffers(0, 1, &quadVertexBuffer, &stride, &offset);
        context->VSSetShader(QuadVertexShader.Get(), nullptr, 0);
        context->PSSetShader(QuadPixelShader.Get(), nullptr, 0);
        if (rgbFontCoverage) {
            context->PSSetShader(allowClearType && !ActiveRenderTarget && AlphaMode == Win32RenderAlphaMode::Straight
                ? FontClearTypePixelShader.Get() : FontGrayscalePixelShader.Get(), nullptr, 0);
        }
        context->PSSetShaderResources(0, 1, &textureView);
        ID3D11SamplerState* samplerState = TextureSamplerState.Get();
        context->PSSetSamplers(0, 1, &samplerState);
        return true;
    }

    /// Binds this view's transfer and Windows UI white without altering shader coverage or scene exposure.
    void Win32RenderManager2D::BindOutputEncoding(bool premultipliedSource,bool linearSource) {
        if(!OutputEncodingBuffer) {
            D3D11_BUFFER_DESC description{};description.ByteWidth=16;description.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            ThrowIfFailed(Bootstrap.GetDevice()->CreateBuffer(&description,nullptr,&OutputEncodingBuffer),"Create native output encoding constants failed.");
        }
        const bool hdr=ActiveRenderTarget?ActiveRenderTarget->LinearHdrColor:OutputBootstrap->IsHdrOutput();
        const float values[4]={hdr?1.f:0.f,hdr?OutputBootstrap->GetSdrWhiteScale():1.f,premultipliedSource?1.f:0.f,linearSource?1.f:0.f};
        auto* context=Bootstrap.GetDeviceContext();context->UpdateSubresource(OutputEncodingBuffer.Get(),0,nullptr,values,0,0);
        auto* buffer=OutputEncodingBuffer.Get();context->PSSetConstantBuffers(13,1,&buffer);
    }

    /// Configures the DirectX11 state used by one rounded-rect SDF draw.
    bool Win32RenderManager2D::PrepareRoundedRectDraw() {
        if(!EnsurePipelineState()) return false;
        BindOutputEncoding();

        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        ID3D11RenderTargetView* renderTargetView = ActiveRenderTarget ? ActiveRenderTarget->TargetView.Get() : OutputBootstrap->GetRenderTargetView();
        ID3D11DepthStencilView* depthStencilView = ActiveRenderTarget ? ActiveRenderTarget->DepthView.Get() : OutputBootstrap->GetDepthStencilView();
        context->OMSetRenderTargets(1, &renderTargetView, depthStencilView);
        context->RSSetViewports(1, &CurrentViewport);
        context->RSSetState((!ActiveRenderTarget && OutputBootstrap->GetSampleCount() == 4) ? MultisampleRasterizerState.Get() : RasterizerState.Get());
        ApplyScissorRect();
        context->OMSetDepthStencilState(DepthStencilState.Get(), 0);

        const float blendFactor[] = { 0.0f, 0.0f, 0.0f, 0.0f };
        if (ActiveRenderTarget || AlphaMode == Win32RenderAlphaMode::Premultiplied) {
            context->OMSetBlendState(PremultipliedDestinationBlendState.Get(), blendFactor, 0xFFFFFFFFu);
        } else {
            context->OMSetBlendState(AlphaBlendState.Get(), blendFactor, 0xFFFFFFFFu);
        }
        context->IASetInputLayout(QuadInputLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        const UINT stride = sizeof(Win32QuadVertex);
        const UINT offset = 0;
        ID3D11Buffer* quadVertexBuffer = QuadVertexBuffer.Get();
        context->IASetVertexBuffers(0, 1, &quadVertexBuffer, &stride, &offset);
        context->VSSetShader(RoundedRectVertexShader.Get(), nullptr, 0);
        context->PSSetShader(RoundedRectPixelShader.Get(), nullptr, 0);
        ID3D11Buffer* roundedRectConstantBuffer = RoundedRectConstantBuffer.Get();
        context->VSSetConstantBuffers(0, 1, &roundedRectConstantBuffer);
        context->PSSetConstantBuffers(0, 1, &roundedRectConstantBuffer);
        return true;
    }

    /// Applies the currently active scissor rectangle, or falls back to the full viewport when clipping is inactive.
    void Win32RenderManager2D::ApplyScissorRect() {
        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        if (context == nullptr) {
            return;
        }

        if (!HasActiveViewport) {
            return;
        }

        if (HasActiveClipRect) {
            context->RSSetScissorRects(1, &CurrentScissorRect);
            return;
        }

        const LONG viewportLeft = static_cast<LONG>(std::floor(CurrentViewport.TopLeftX));
        const LONG viewportTop = static_cast<LONG>(std::floor(CurrentViewport.TopLeftY));
        const LONG viewportRight = static_cast<LONG>(std::ceil(CurrentViewport.TopLeftX + CurrentViewport.Width));
        const LONG viewportBottom = static_cast<LONG>(std::ceil(CurrentViewport.TopLeftY + CurrentViewport.Height));
        D3D11_RECT viewportRect {
            viewportLeft,
            viewportTop,
            viewportRight,
            viewportBottom
        };
        context->RSSetScissorRects(1, &viewportRect);
    }

    /// Pushes one clip rectangle onto the active stack after converting it into the current viewport's scissor space.
    void Win32RenderManager2D::PushClipRect(float4 clipRect) {
        D3D11_RECT scissorRect = ResolveScissorRect(clipRect);
        ClipRectStack.push_back(scissorRect);
        CurrentScissorRect = scissorRect;
        HasActiveClipRect = true;
    }

    /// Pops the most recent clip rectangle and restores the previous scissor state.
    void Win32RenderManager2D::PopClipRect() {
        if (ClipRectStack.empty()) {
            HasActiveClipRect = false;
            return;
        }

        ClipRectStack.pop_back();
        if (ClipRectStack.empty()) {
            HasActiveClipRect = false;
            return;
        }

        CurrentScissorRect = ClipRectStack.back();
        HasActiveClipRect = true;
    }

    /// Resolves one raw clip rectangle into a viewport-clamped Direct3D scissor rectangle.
    D3D11_RECT Win32RenderManager2D::ResolveScissorRect(float4 clipRect) const {
        const LONG viewportLeft = static_cast<LONG>(std::floor(CurrentViewport.TopLeftX));
        const LONG viewportTop = static_cast<LONG>(std::floor(CurrentViewport.TopLeftY));
        const LONG viewportRight = static_cast<LONG>(std::ceil(CurrentViewport.TopLeftX + CurrentViewport.Width));
        const LONG viewportBottom = static_cast<LONG>(std::ceil(CurrentViewport.TopLeftY + CurrentViewport.Height));

        const LONG clipLeft = static_cast<LONG>(std::floor(clipRect.X.ToDouble()));
        const LONG clipTop = static_cast<LONG>(std::floor(clipRect.Y.ToDouble()));
        const LONG clipRight = static_cast<LONG>(std::ceil((clipRect.X + clipRect.Z).ToDouble()));
        const LONG clipBottom = static_cast<LONG>(std::ceil((clipRect.Y + clipRect.W).ToDouble()));

        return D3D11_RECT {
            std::max(viewportLeft, clipLeft),
            std::max(viewportTop, clipTop),
            std::min(viewportRight, clipRight),
            std::min(viewportBottom, clipBottom)
        };
    }

    /// Draws one textured quad in window-space pixel coordinates.
    void Win32RenderManager2D::DrawTexturedQuad(
        ID3D11ShaderResourceView* textureView,
        float x,
        float y,
        float width,
        float height,
        float4 sourceRect,
        byte4 color,
        bool rgbFontCoverage,
        bool allowClearType) {
        if (!HasActiveViewport || textureView == nullptr || width <= 0.0f || height <= 0.0f || CurrentViewport.Width <= 0.0f || CurrentViewport.Height <= 0.0f) {
            return;
        }

        if(!PrepareTexturedQuadDraw(textureView, rgbFontCoverage, allowClearType)) return;

        const float leftNdc = (((x - CurrentViewport.TopLeftX) / CurrentViewport.Width) * 2.0f) - 1.0f;
        const float rightNdc = ((((x + width) - CurrentViewport.TopLeftX) / CurrentViewport.Width) * 2.0f) - 1.0f;
        const float topNdc = 1.0f - (((y - CurrentViewport.TopLeftY) / CurrentViewport.Height) * 2.0f);
        const float bottomNdc = 1.0f - ((((y + height) - CurrentViewport.TopLeftY) / CurrentViewport.Height) * 2.0f);
        const DirectX::XMFLOAT4 tint = ConvertColor(color);

        std::array<Win32QuadVertex, 4> vertices = {
            Win32QuadVertex { DirectX::XMFLOAT3(leftNdc, bottomNdc, 0.0f), DirectX::XMFLOAT2(sourceRect.X.ToSingle(), static_cast<float>(sourceRect.Y + sourceRect.W)), tint },
            Win32QuadVertex { DirectX::XMFLOAT3(leftNdc, topNdc, 0.0f), DirectX::XMFLOAT2(sourceRect.X.ToSingle(), sourceRect.Y.ToSingle()), tint },
            Win32QuadVertex { DirectX::XMFLOAT3(rightNdc, bottomNdc, 0.0f), DirectX::XMFLOAT2(static_cast<float>(sourceRect.X + sourceRect.Z), static_cast<float>(sourceRect.Y + sourceRect.W)), tint },
            Win32QuadVertex { DirectX::XMFLOAT3(rightNdc, topNdc, 0.0f), DirectX::XMFLOAT2(static_cast<float>(sourceRect.X + sourceRect.Z), sourceRect.Y.ToSingle()), tint }
        };

        DrawQuadVertices(vertices.data(), static_cast<UINT>(vertices.size()));
    }

    /// Projects resolved sprite corners without decomposing their affine transform.
    void Win32RenderManager2D::DrawSpriteQuad(
        ID3D11ShaderResourceView* textureView,
        SpriteQuad2D quad,
        float4 sourceRect,
        byte4 color, bool premultipliedSource) {
        if (!HasActiveViewport || textureView == nullptr || CurrentViewport.Width <= 0.0f || CurrentViewport.Height <= 0.0f) {
            return;
        }

        if(!PrepareTexturedQuadDraw(textureView,false,true,premultipliedSource)) return;

        const DirectX::XMFLOAT4 tint = ConvertColor(color);

        const float bottomLeftNdcX = static_cast<float>((((quad.BottomLeft.X - CurrentViewport.TopLeftX) / CurrentViewport.Width) * 2.0f) - 1.0f);
        const float bottomLeftNdcY = static_cast<float>(1.0f - (((quad.BottomLeft.Y - CurrentViewport.TopLeftY) / CurrentViewport.Height) * 2.0f));
        const float topLeftNdcX = static_cast<float>((((quad.TopLeft.X - CurrentViewport.TopLeftX) / CurrentViewport.Width) * 2.0f) - 1.0f);
        const float topLeftNdcY = static_cast<float>(1.0f - (((quad.TopLeft.Y - CurrentViewport.TopLeftY) / CurrentViewport.Height) * 2.0f));
        const float bottomRightNdcX = static_cast<float>((((quad.BottomRight.X - CurrentViewport.TopLeftX) / CurrentViewport.Width) * 2.0f) - 1.0f);
        const float bottomRightNdcY = static_cast<float>(1.0f - (((quad.BottomRight.Y - CurrentViewport.TopLeftY) / CurrentViewport.Height) * 2.0f));
        const float topRightNdcX = static_cast<float>((((quad.TopRight.X - CurrentViewport.TopLeftX) / CurrentViewport.Width) * 2.0f) - 1.0f);
        const float topRightNdcY = static_cast<float>(1.0f - (((quad.TopRight.Y - CurrentViewport.TopLeftY) / CurrentViewport.Height) * 2.0f));

        std::array<Win32QuadVertex, 4> vertices = {
            Win32QuadVertex { DirectX::XMFLOAT3(bottomLeftNdcX, bottomLeftNdcY, 0.0f), DirectX::XMFLOAT2(sourceRect.X.ToSingle(), static_cast<float>(sourceRect.Y + sourceRect.W)), tint },
            Win32QuadVertex { DirectX::XMFLOAT3(topLeftNdcX, topLeftNdcY, 0.0f), DirectX::XMFLOAT2(sourceRect.X.ToSingle(), sourceRect.Y.ToSingle()), tint },
            Win32QuadVertex { DirectX::XMFLOAT3(bottomRightNdcX, bottomRightNdcY, 0.0f), DirectX::XMFLOAT2(static_cast<float>(sourceRect.X + sourceRect.Z), static_cast<float>(sourceRect.Y + sourceRect.W)), tint },
            Win32QuadVertex { DirectX::XMFLOAT3(topRightNdcX, topRightNdcY, 0.0f), DirectX::XMFLOAT2(static_cast<float>(sourceRect.X + sourceRect.Z), sourceRect.Y.ToSingle()), tint }
        };

        DrawQuadVertices(vertices.data(), static_cast<UINT>(vertices.size()));
    }

    /// Uploads quad vertices into the reusable dynamic buffer and issues one draw from the written range.
    void Win32RenderManager2D::DrawQuadVertices(const void* vertices, UINT vertexCount) {
        if (vertices == nullptr || vertexCount == 0U) {
            return;
        }

        if (QuadVertexBuffer == nullptr || QuadVertexCapacity < vertexCount) {
            throw std::runtime_error("Windows 2D quad vertex buffer must be initialized before drawing.");
        }

        bool shouldDiscard = QuadVertexCursor == 0 || QuadVertexCursor + vertexCount > QuadVertexCapacity;
        if (shouldDiscard) {
            QuadVertexCursor = 0;
        }

        const UINT startVertex = QuadVertexCursor;
        QuadVertexCursor += vertexCount;

        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        D3D11_MAPPED_SUBRESOURCE mappedResource {};
        ThrowIfFailed(
            context->Map(
                QuadVertexBuffer.Get(),
                0,
                shouldDiscard ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE,
                0,
                &mappedResource),
            "ID3D11DeviceContext::Map failed for the Windows 2D quad vertex buffer.");

        Win32QuadVertex* vertexData = static_cast<Win32QuadVertex*>(mappedResource.pData);
        std::memcpy(vertexData + startVertex, vertices, sizeof(Win32QuadVertex) * vertexCount);
        context->Unmap(QuadVertexBuffer.Get(), 0);
        context->Draw(vertexCount, startVertex);
    }

    /// Draws one solid-color rectangle in window-space pixel coordinates.
    void Win32RenderManager2D::DrawSolidRect(float x, float y, float width, float height, byte4 color) {
        DrawTexturedQuad(WhiteShaderResourceView.Get(), x, y, width, height, float4(0.0f, 0.0f, 1.0f, 1.0f), color);
    }

    /// Draws one rounded rectangle using the native signed-distance-field shader path.
    void Win32RenderManager2D::DrawRoundedRectSdf(float4 bounds, float radius, float borderThickness, byte4 fillColor, byte4 borderColor, int32_t corners) {
        if (!HasActiveViewport || bounds.Z <= 0.0f || bounds.W <= 0.0f || CurrentViewport.Width <= 0.0f || CurrentViewport.Height <= 0.0f) {
            return;
        }

        if(!PrepareRoundedRectDraw()) return;

        const float leftNdc = static_cast<float>((((bounds.X - CurrentViewport.TopLeftX) / CurrentViewport.Width) * 2.0f) - 1.0f);
        const float rightNdc = static_cast<float>(((((bounds.X + bounds.Z) - CurrentViewport.TopLeftX) / CurrentViewport.Width) * 2.0f) - 1.0f);
        const float topNdc = static_cast<float>(1.0f - (((bounds.Y - CurrentViewport.TopLeftY) / CurrentViewport.Height) * 2.0f));
        const float bottomNdc = static_cast<float>(1.0f - ((((bounds.Y + bounds.W) - CurrentViewport.TopLeftY) / CurrentViewport.Height) * 2.0f));

        std::array<Win32QuadVertex, 4> vertices = {
            Win32QuadVertex { DirectX::XMFLOAT3(leftNdc, bottomNdc, 0.0f), DirectX::XMFLOAT2(0.0f, 1.0f), DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f) },
            Win32QuadVertex { DirectX::XMFLOAT3(leftNdc, topNdc, 0.0f), DirectX::XMFLOAT2(0.0f, 0.0f), DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f) },
            Win32QuadVertex { DirectX::XMFLOAT3(rightNdc, bottomNdc, 0.0f), DirectX::XMFLOAT2(1.0f, 1.0f), DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f) },
            Win32QuadVertex { DirectX::XMFLOAT3(rightNdc, topNdc, 0.0f), DirectX::XMFLOAT2(1.0f, 0.0f), DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f) }
        };

        Win32RoundedRectShaderConstants constants {};
        constants.DestRect = DirectX::XMFLOAT4(bounds.X.ToSingle(), bounds.Y.ToSingle(), bounds.Z.ToSingle(), bounds.W.ToSingle());
        constants.Params1 = DirectX::XMFLOAT4(radius, borderThickness, 1.0f, static_cast<float>(corners));
        constants.FillColor = ConvertColor(fillColor);
        constants.BorderColor = ConvertColor(borderColor);
        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        context->UpdateSubresource(RoundedRectConstantBuffer.Get(), 0, nullptr, &constants, 0, 0);
        DrawQuadVertices(vertices.data(), static_cast<UINT>(vertices.size()));
    }

    /// Draws every queued 2D drawable for one camera.
    void Win32RenderManager2D::RenderCamera(ICamera* camera) {
        HELENGINE_TRACY_ZONE_N("D3D11.Draw2D");
        HELENGINE_TRACY_GPU_ZONE_N("D3D11.Draw2D");
        if (camera == nullptr) {
            throw new ArgumentNullException("camera");
        }

        if (!IsAlphaModeConfigured) {
            throw std::logic_error("The Windows 2D render bridge alpha mode must be configured before the first 2D pass.");
        }

        if(!EnsurePipelineState()) return;

        Entity* cameraParent = camera->get_Parent();
        if (cameraParent == nullptr || !cameraParent->get_IsHierarchyEnabled()) {
            return;
        }

        IRenderQueue2D* renderQueue = camera->get_RenderQueue2D();
        if (renderQueue == nullptr) {
            return;
        }

#if __has_include("RenderCommandListBuilder2D.hpp")
        if (!CommandListBuilder) {
            CommandListBuilder = std::make_unique<RenderCommandListBuilder2D>();
#if __has_include("ISystemTextBackend.hpp")
            CommandListBuilder->set_SystemTextBackend(SystemText.get());
#endif
#if defined(TRACY_ENABLE) && __has_include("IRuntimeCpuProfileSink.hpp")
            CommandListBuilder->SetCpuProfileSink(GetWindowsCpuProfileSink());
#endif
        }

        RenderCommandList2D* commandList = CommandListBuilder->Build(renderQueue);
        if (commandList == nullptr || commandList->get_Count() <= 0) {
            return;
        }
#endif

        CurrentViewport = ResolveViewport(camera);
        HasActiveViewport = true;
        QuadVertexCursor = 0;
        ClipRectStack.clear();
        HasActiveClipRect = false;
        if (!HasWritten2DSummary) {
            AppendRenderDiagnosticsLine(
                "2d.render_camera queue_count=" + std::to_string(renderQueue->get_Count())
                + " viewport="
                + std::to_string(CurrentViewport.TopLeftX) + ","
                + std::to_string(CurrentViewport.TopLeftY) + ","
                + std::to_string(CurrentViewport.Width) + ","
                + std::to_string(CurrentViewport.Height));
        }

#if __has_include("RenderCommandListBuilder2D.hpp")
        int texturedQuadCount = 0;
        int glyphQuadCount = 0;
        int roundedRectCount = 0;
        const int32_t commandCount = commandList->get_Count();
        DrawCommands(commandList, texturedQuadCount, glyphQuadCount, roundedRectCount, false);
        FlushReleasedTextures();
#else
        renderQueue->VisitOrdered(this);
#endif

        if (!HasWritten2DSummary) {
            AppendRenderDiagnosticsLine(
                std::string("2d.summary")
#if __has_include("RenderCommandListBuilder2D.hpp")
                + " command_count=" + std::to_string(commandCount)
                + " command_textured_quads=" + std::to_string(texturedQuadCount)
                + " command_glyph_quads=" + std::to_string(glyphQuadCount)
                + " command_rounded_rects=" + std::to_string(roundedRectCount));
#else
                + " visits=" + std::to_string(Logged2DVisitCount)
                + " rects=" + std::to_string(Logged2DRectCount)
                + " texts=" + std::to_string(Logged2DTextCount)
                + " sprites=" + std::to_string(Logged2DSpriteCount)
                + " text_early_returns=" + std::to_string(Logged2DTextEarlyReturnCount));
#endif
            HasWritten2DSummary = true;
        }
        ClipRectStack.clear();
        HasActiveClipRect = false;
        HasActiveViewport = false;
    }

    /// Draws the final indicator independently of authored cameras, clipping and depth state.
    void Win32RenderManager2D::RenderDebugBuildIndicator() {
#if __has_include("RenderCommandListBuilder2D.hpp")
        if(!EnsurePipelineState()) return;
        auto* commands = BuildDebugBuildIndicatorCommands(static_cast<int32_t>(OutputBootstrap->GetWidth()), static_cast<int32_t>(OutputBootstrap->GetHeight()));
        if (!commands) return;
        if (!IsAlphaModeConfigured) throw std::logic_error("The Windows 2D bridge requires a configured alpha mode before the final pass.");
        CurrentViewport = {0.0f, 0.0f, static_cast<float>(OutputBootstrap->GetWidth()), static_cast<float>(OutputBootstrap->GetHeight()), 0.0f, 1.0f};
        HasActiveViewport = true; QuadVertexCursor = 0;
        ClipRectStack.clear(); HasActiveClipRect = false;
        int texturedQuadCount = 0, glyphQuadCount = 0, roundedRectCount = 0;
        DrawCommands(commands, texturedQuadCount, glyphQuadCount, roundedRectCount, true);
        ClipRectStack.clear(); HasActiveClipRect = false; HasActiveViewport = false;
#endif
    }

    /// Reuses retained command decoding for authored cameras and the final physical overlay.
    void Win32RenderManager2D::DrawCommands(RenderCommandList2D* commandList, int& texturedQuadCount, int& glyphQuadCount, int& roundedRectCount, bool finalOverlay) {
#if __has_include("RenderCommandListBuilder2D.hpp")
        const int32_t commandCount = commandList->get_Count();
        for (int32_t commandIndex = 0; commandIndex < commandCount; commandIndex++) {
            RenderCommand2DType commandType = commandList->GetCommandType(commandIndex);
            if (commandType == RenderCommand2DType::ClipPush) {
                const int32_t payloadIndex = commandList->GetClipPushPayloadIndex(commandIndex);
                PushClipRect(commandList->GetClipPushRect(payloadIndex));
                continue;
            }

            if (commandType == RenderCommand2DType::ClipPop) {
                PopClipRect();
                continue;
            }

            if (commandType == RenderCommand2DType::TexturedQuad) {
                texturedQuadCount++;
                const int32_t payloadIndex = commandList->GetTexturedQuadPayloadIndex(commandIndex);
                RuntimeTexture* texture = commandList->GetTexturedQuadTexture(payloadIndex);
                ID3D11ShaderResourceView* textureView = ResolveTextureResourceView(texture);
                if (textureView == nullptr) {
                    continue;
                }

                const SpriteQuad2D quad = commandList->GetTexturedQuadGeometry(payloadIndex);
                if (!HasWritten2DDraw) {
                    AppendRenderDiagnosticsLine("2d.command textured_quad top_left="
                        + std::to_string(quad.TopLeft.X.ToDouble()) + "," + std::to_string(quad.TopLeft.Y.ToDouble()));
                    HasWritten2DDraw = true;
                }
                DrawSpriteQuad(textureView, quad,
                    commandList->GetTexturedQuadSourceRect(payloadIndex),
                    commandList->GetTexturedQuadColor(payloadIndex),texture->get_IsPremultipliedAlpha());
                continue;
            }

            if (commandType == RenderCommand2DType::GlyphQuad) {
                glyphQuadCount++;
                const int32_t payloadIndex = commandList->GetGlyphQuadPayloadIndex(commandIndex);
                RuntimeTexture* texture = commandList->GetGlyphQuadTexture(payloadIndex);
                ID3D11ShaderResourceView* textureView = ResolveTextureResourceView(texture);
                if (textureView == nullptr) {
                    continue;
                }

                const float4 bounds = commandList->GetGlyphQuadBounds(payloadIndex);
                if (!HasWritten2DDraw) {
                    AppendRenderDiagnosticsLine(
                        "2d.command glyph_quad bounds="
                        + std::to_string(bounds.X.ToDouble()) + ","
                        + std::to_string(bounds.Y.ToDouble()) + ","
                        + std::to_string(bounds.Z.ToDouble()) + ","
                        + std::to_string(bounds.W.ToDouble()));
                    HasWritten2DDraw = true;
                }

                DrawTexturedQuad(
                    textureView,
                    bounds.X.ToSingle(),
                    bounds.Y.ToSingle(),
                    bounds.Z.ToSingle(),
                    bounds.W.ToSingle(),
                    commandList->GetGlyphQuadSourceRect(payloadIndex),
                    commandList->GetGlyphQuadColor(payloadIndex),
                    finalOverlay && texture->get_UsesRgbFontCoverage(),
                    false);
                continue;
            }

            if (commandType == RenderCommand2DType::RoundedRect) {
                roundedRectCount++;
                const int32_t payloadIndex = commandList->GetRoundedRectPayloadIndex(commandIndex);
                const float4 bounds = commandList->GetRoundedRectBounds(payloadIndex);

                if (!HasWritten2DDraw) {
                    AppendRenderDiagnosticsLine(
                        "2d.command rounded_rect bounds="
                        + std::to_string(bounds.X.ToDouble()) + ","
                        + std::to_string(bounds.Y.ToDouble()) + ","
                        + std::to_string(bounds.Z.ToDouble()) + ","
                        + std::to_string(bounds.W.ToDouble())
                        );
                    HasWritten2DDraw = true;
                }

                DrawRoundedRectSdf(
                    bounds,
                    static_cast<float>(commandList->GetRoundedRectRadius(payloadIndex)),
                    static_cast<float>(commandList->GetRoundedRectBorderThickness(payloadIndex)),
                    commandList->GetRoundedRectFillColor(payloadIndex),
                    commandList->GetRoundedRectBorderColor(payloadIndex),
                    static_cast<int32_t>(commandList->GetRoundedRectCorners(payloadIndex)));
                continue;
            }
        }
#endif
    }

    /// Visits one queued 2D drawable and lets it dispatch into the concrete draw methods.
    void Win32RenderManager2D::Visit(IDrawable2D* drawable) {
        if (drawable == nullptr) {
            return;
        }

        if (!HasWritten2DSummary) {
            Logged2DVisitCount++;
        }

        if (!HasWritten2DDraw) {
            AppendRenderDiagnosticsLine("2d.visit drawable");
        }

        drawable->Draw();
    }

    /// Resolves a camera viewport against the current swap-chain size.
    D3D11_VIEWPORT Win32RenderManager3D::ResolveViewport(ICamera* camera) const {
        const float4 rawViewport = camera->get_Viewport();
        float offsetX = rawViewport.X.ToSingle();
        float offsetY = rawViewport.Y.ToSingle();
        float width = rawViewport.Z.ToSingle();
        float height = rawViewport.W.ToSingle();

        if (width <= 1.0f && height <= 1.0f && width > 0.0f && height > 0.0f) {
            offsetX *= static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Width() : OutputBootstrap->GetWidth()));
            offsetY *= static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Height() : OutputBootstrap->GetHeight()));
            width *= static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Width() : OutputBootstrap->GetWidth()));
            height *= static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Height() : OutputBootstrap->GetHeight()));
        }

        if (width <= 0.0f || height <= 0.0f) {
            offsetX = 0.0f;
            offsetY = 0.0f;
            width = static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Width() : OutputBootstrap->GetWidth()));
            height = static_cast<float>((camera->get_RenderTarget() ? camera->get_RenderTarget()->get_Height() : OutputBootstrap->GetHeight()));
        }

        D3D11_VIEWPORT viewport {};
        viewport.TopLeftX = offsetX;
        viewport.TopLeftY = offsetY;
        viewport.Width = width;
        viewport.Height = height;
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        return viewport;
    }

    /// Returns the number of uploaded texture resources currently cached by the Windows bridge.
    std::size_t Win32RenderManager2D::GetTextureResourceCount() const {
        return TextureResources.size();
    }

    /// Returns the number of engine-owned uploaded texture resources currently cached by the Windows bridge.
    std::size_t Win32RenderManager2D::GetEngineOwnedTextureResourceCount() const {
        return EngineOwnedTextureResourceIds.size();
    }

    /// Builds a runtime texture and shares one canonical native resource per texture id.
    RuntimeTexture* Win32RenderManager2D::BuildTextureFromRaw(TextureAsset* data) { return UploadRawTexture(data,false); }

    /// Supplies the same mipmapped raw upload contract used by layer inspection on Apple.
    RuntimeTexture* Win32RenderManager2D::BuildMipmappedTextureFromRaw(TextureAsset* data) { return UploadRawTexture(data,true); }

    /// Uploads validated RGBA pixels with explicit mip policy and existing resource-owner accounting.
    RuntimeTexture* Win32RenderManager2D::UploadRawTexture(TextureAsset* data, bool mipmapped) {
        if (data == nullptr) {
            throw new ArgumentNullException("data");
        }

        std::string textureId = data->get_Id().raw();
        if (textureId.empty()) {
            textureId = BuildGeneratedTextureResourceId();
        }

        if (data->Colors == nullptr || data->Colors->Length == 0) {
            throw new InvalidOperationException("Texture assets must include embedded color data.");
        }

        if (data->Width == 0 || data->Height == 0) {
            throw new InvalidOperationException("Texture assets must define a non-zero width and height.");
        }

        if (data->ColorFormat != TextureAssetColorFormat::Rgba32) {
            throw new InvalidOperationException(
                "Windows raw texture uploads require RGBA32 color data for asset '"
                + textureId
                + "'.");
        }

        const std::uint64_t expectedColorByteCount = static_cast<std::uint64_t>(data->Width)
            * static_cast<std::uint64_t>(data->Height)
            * 4ULL;
        if (static_cast<std::uint64_t>(data->Colors->Length) != expectedColorByteCount) {
            throw new InvalidOperationException(
                "Windows raw texture upload payload length mismatch for asset '"
                + textureId
                + "': expected "
                + std::to_string(expectedColorByteCount)
                + " bytes for "
                + std::to_string(data->Width)
                + "x"
                + std::to_string(data->Height)
                + " RGBA32 pixels, received "
                + std::to_string(data->Colors->Length)
                + ".");
        }

        auto existingResource = TextureResources.find(textureId);
        if (existingResource != TextureResources.end()) {
            if (existingResource->second == nullptr
                || existingResource->second->Texture == nullptr
                || existingResource->second->ShaderResourceView == nullptr) {
                throw new InvalidOperationException("Windows texture resource cache contains an invalid resource.");
            }
            if (existingResource->second->Width != data->Width
                || existingResource->second->Height != data->Height) {
                throw new InvalidOperationException(
                    "Cannot rebuild a live Windows texture id with different dimensions while owners remain.");
            }

            D3D11_TEXTURE2D_DESC existingDescription{};
            existingResource->second->Texture->GetDesc(&existingDescription);
            if (((existingDescription.MiscFlags & D3D11_RESOURCE_MISC_GENERATE_MIPS) != 0) != mipmapped) {
                throw new InvalidOperationException("Cannot rebuild a live Windows texture id with a different mip policy while owners remain.");
            }

            RuntimeTexture* runtimeTexture = new RuntimeTexture();
            runtimeTexture->set_Id(textureId);
            runtimeTexture->set_Width(data->Width);
            runtimeTexture->set_Height(data->Height);
            runtimeTexture->set_IsEngineOwned(data->IsEngineOwned);

            Win32TextureResource* sharedResource = existingResource->second.get();
            RuntimeTextureResourceOwners.emplace(runtimeTexture, sharedResource);
            existingResource->second->OwnerCount++;
            if (data->IsEngineOwned) {
                sharedResource->EngineOwnedOwnerCount++;
                EngineOwnedTextureResourceIds.insert(textureId);
            }
            RuntimeRenderDiagnostics::RecordAssetBuild(
                "texture",
                textureId,
                BuildTextureDiagnosticsDetail(data, textureId),
                TextureResources.size());
            return runtimeTexture;
        }

        Win32TextureResource textureResource;
#ifdef HELENGINE_LIGHTMAP
        textureResource.LightmapRgba.assign(data->Colors->Data,data->Colors->Data+data->Colors->Length);
#endif
        textureResource.Width = data->Width;
        textureResource.Height = data->Height;
        textureResource.OwnerCount = 1;
        textureResource.EngineOwnedOwnerCount = data->IsEngineOwned ? 1 : 0;
        ThrowIfFailed(DirectX11RawTextureUpload::Create(Bootstrap.GetDevice(),Bootstrap.GetDeviceContext(),
            static_cast<UINT>(data->Width),static_cast<UINT>(data->Height),data->Colors->Data,mipmapped,
            textureResource.Texture,textureResource.ShaderResourceView),
            "DirectX11 raw texture upload failed.");

        RuntimeTexture* runtimeTexture = new RuntimeTexture();
        runtimeTexture->set_Id(textureId);
        runtimeTexture->set_Width(data->Width);
        runtimeTexture->set_Height(data->Height);
        runtimeTexture->set_IsEngineOwned(data->IsEngineOwned);

        auto insertedResource = TextureResources.emplace(
            textureId,
            std::make_unique<Win32TextureResource>(std::move(textureResource)));
        Win32TextureResource* ownedResource = insertedResource.first->second.get();
        RuntimeTextureResourceOwners.emplace(runtimeTexture, ownedResource);
        if (data->IsEngineOwned) {
            EngineOwnedTextureResourceIds.insert(textureId);
        }
        RuntimeRenderDiagnostics::RecordAssetBuild(
            "texture",
            textureId,
            BuildTextureDiagnosticsDetail(data, textureId),
            TextureResources.size());
        return runtimeTexture;
    }

    /// Borrows the application's device without creating a second device or adapter relationship.
    ID3D11Device* Win32RenderManager2D::GetGraphicsDevice() const { return Bootstrap.GetDevice(); }

    /// Borrows the application's immediate context for scoped native composition.
    ID3D11DeviceContext* Win32RenderManager2D::GetGraphicsContext() const { return Bootstrap.GetDeviceContext(); }

    /// Creates a retained camera target through the shared texture registry.
    RenderTarget* Win32RenderManager3D::CreateRenderTarget(int32_t width,int32_t height) {return RenderManager2DBridge->CreateCameraTarget(width,height,false);}
    /// Creates a filtered target without changing the editable vector source.
    RenderTarget* Win32RenderManager3D::CreateMipmappedRenderTarget(int32_t width,int32_t height) {return RenderManager2DBridge->CreateCameraTarget(width,height,true);}
    /// Allocates transparent SDR or linear FP16 RGBA with one depth/stencil attachment and an optional full mip chain.
    RenderTarget* Win32RenderManager2D::CreateCameraTarget(int32_t width,int32_t height,bool mipmapped,bool linearHdr) {
        if(width<=0 || height<=0 || width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
            throw std::invalid_argument("Camera target dimensions exceed the Direct3D11 limit");
        auto resource=std::make_unique<Win32TextureResource>();auto* device=Bootstrap.GetDevice();
        D3D11_TEXTURE2D_DESC desc{};desc.Width=width;desc.Height=height;desc.MipLevels=mipmapped?0:1;desc.ArraySize=1;
        desc.Format=linearHdr?DXGI_FORMAT_R16G16B16A16_FLOAT:DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags=mipmapped?D3D11_RESOURCE_MISC_GENERATE_MIPS:0;
        ThrowIfFailed(device->CreateTexture2D(&desc,nullptr,&resource->Texture),"Create camera color target");
        ThrowIfFailed(device->CreateRenderTargetView(resource->Texture.Get(),nullptr,&resource->TargetView),"Create camera color view");
        ThrowIfFailed(device->CreateShaderResourceView(resource->Texture.Get(),nullptr,&resource->ShaderResourceView),"Create camera sampled view");
        desc.MipLevels=1;desc.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;desc.MiscFlags=0;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> depth;ThrowIfFailed(device->CreateTexture2D(&desc,nullptr,&depth),"Create camera depth");
        ThrowIfFailed(device->CreateDepthStencilView(depth.Get(),nullptr,&resource->DepthView),"Create camera depth view");
        const float clear[4]={0,0,0,0};Bootstrap.GetDeviceContext()->ClearRenderTargetView(resource->TargetView.Get(),clear);
        Bootstrap.GetDeviceContext()->ClearDepthStencilView(resource->DepthView.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1,0);
        if(mipmapped)Bootstrap.GetDeviceContext()->GenerateMips(resource->ShaderResourceView.Get());
        resource->Width=width;resource->Height=height;resource->GenerateMips=mipmapped;resource->LinearHdrColor=linearHdr;resource->OwnerCount=resource->EngineOwnedOwnerCount=1;
        auto target=std::make_unique<RenderTarget>();const auto id=BuildGeneratedTextureResourceId();
        target->set_Id(id);target->set_Width(width);target->set_Height(height);target->set_CanSampleAsTexture(true);target->set_HasDepthBuffer(true);
        target->set_IsEngineOwned(true);target->set_IsPremultipliedAlpha(true);
        TextureResources.emplace(id,std::move(resource));RuntimeTextureResourceOwners.emplace(target.get(),TextureResources.at(id).get());EngineOwnedTextureResourceIds.insert(id);
        return target.release();
    }
    /// Resolves a same-device target and rejects disposed wrappers or mutated attachment metadata.
    Win32TextureResource* Win32RenderManager2D::SelectCameraTarget(RenderTarget* target) {
        if(!target){ActiveRenderTarget=nullptr;return nullptr;}
        auto found=RuntimeTextureResourceOwners.find(target);
        if(found==RuntimeTextureResourceOwners.end() || target->get_IsDisposed() || !target->get_HasDepthBuffer() || !target->get_CanSampleAsTexture()
            || !found->second->TargetView || target->get_Width()!=found->second->Width || target->get_Height()!=found->second->Height)
            throw std::invalid_argument("Camera target is foreign, released, or has mutated attachment metadata");
        ActiveRenderTarget=found->second;return ActiveRenderTarget;
    }
    /// Draws a retained pass in physical output coordinates; shader unpremultiplication occurs exactly once.
    bool Win32RenderManager2D::CompositeColorLayer(RenderTarget* target) {
        auto found=RuntimeTextureResourceOwners.find(target);
        if(found==RuntimeTextureResourceOwners.end())throw std::logic_error("Retained layer target was released prematurely.");
        CurrentViewport={0,0,float(OutputBootstrap->GetWidth()),float(OutputBootstrap->GetHeight()),0,1};
        HasActiveViewport=true;HasActiveClipRect=false;ClipRectStack.clear();
        if(!PrepareTexturedQuadDraw(found->second->ShaderResourceView.Get(),false,false,true,found->second->LinearHdrColor))return false;
        const DirectX::XMFLOAT4 white(1,1,1,1);
        const Win32QuadVertex vertices[4]={
            {DirectX::XMFLOAT3(-1,-1,0),DirectX::XMFLOAT2(0,1),white},
            {DirectX::XMFLOAT3(-1,1,0),DirectX::XMFLOAT2(0,0),white},
            {DirectX::XMFLOAT3(1,-1,0),DirectX::XMFLOAT2(1,1),white},
            {DirectX::XMFLOAT3(1,1,0),DirectX::XMFLOAT2(1,0),white}};
        DrawQuadVertices(vertices,4);
        ID3D11ShaderResourceView* empty=nullptr;Bootstrap.GetDeviceContext()->PSSetShaderResources(0,1,&empty);
        return true;
    }

    /// Copies a bounded texture region while preserving source ownership and encoded channel values.
    ITextureReadbackOperation* Win32RenderManager2D::ReadTextureRegionAsyncCore(RuntimeTexture* texture,int32_t x,int32_t y,int32_t width,int32_t height) {
        auto found=RuntimeTextureResourceOwners.find(texture);
        if(!texture || texture->get_IsDisposed() || found==RuntimeTextureResourceOwners.end())throw std::invalid_argument("Readback requires a live same-device texture");
        return new Win32TextureReadback(Bootstrap.GetDevice(),Bootstrap.GetDeviceContext(),found->second->Texture.Get(),x,y,width,height,texture->get_IsPremultipliedAlpha());
    }

    /// Imports one native producer's texture into the ordinary renderer ownership and diagnostics contracts.
    RuntimeTexture* Win32RenderManager2D::ImportGpuTexture(ID3D11Texture2D* texture, bool premultipliedAlpha) {
        if (texture == nullptr) { throw std::invalid_argument("A GPU texture is required."); }
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        texture->GetDevice(&device);
        D3D11_TEXTURE2D_DESC description {};
        texture->GetDesc(&description);
        if (device.Get() != Bootstrap.GetDevice() || description.Format != DXGI_FORMAT_R8G8B8A8_UNORM
            || (description.BindFlags & D3D11_BIND_SHADER_RESOURCE) == 0 || description.ArraySize != 1
            || description.MipLevels == 0 || description.SampleDesc.Count != 1
            || description.Width == 0 || description.Height == 0 || description.Width > 65535 || description.Height > 65535) {
            throw std::invalid_argument("GPU imports require a same-device, single-sample RGBA8 shader-readable texture with a valid mip chain.");
        }
        auto resource = std::make_unique<Win32TextureResource>();
        resource->Texture = texture;
        resource->Width = description.Width; resource->Height = description.Height;
        resource->OwnerCount = resource->EngineOwnedOwnerCount = 1;
        ThrowIfFailed(Bootstrap.GetDevice()->CreateShaderResourceView(texture, nullptr, &resource->ShaderResourceView),
            "Cannot create the imported GPU texture's shader resource view.");
        std::string id = BuildGeneratedTextureResourceId();
        auto owner = std::make_unique<RuntimeTexture>();
        owner->set_Id(id); owner->set_Width(description.Width); owner->set_Height(description.Height); owner->set_IsEngineOwned(true);
#if __has_include("IPaintSurfaceFactory.hpp")
        owner->set_IsPremultipliedAlpha(premultipliedAlpha);
#else
        if (premultipliedAlpha) throw std::invalid_argument("This generated runtime does not support premultiplied texture metadata.");
#endif
        TextureResources.emplace(id, std::move(resource));
        RuntimeTextureResourceOwners.emplace(owner.get(), TextureResources.at(id).get());
        EngineOwnedTextureResourceIds.insert(id);
        RuntimeRenderDiagnostics::RecordAssetBuild("texture", id, "same-device GPU import", TextureResources.size());
        return owner.release();
    }

    /// Releases one runtime texture previously created by the Windows renderer.
    void Win32RenderManager2D::ReleaseTexture(RuntimeTexture* texture) {
        if (texture == nullptr) {
            throw std::invalid_argument("Runtime texture must be provided for release.");
        }

        auto owner = RuntimeTextureResourceOwners.find(texture);
        if (owner == RuntimeTextureResourceOwners.end() || owner->second == nullptr) {
            throw std::invalid_argument("Runtime texture was not created by the Windows 2D renderer.");
        }

        Win32TextureResource* ownedResource = owner->second;
        const std::string textureId = texture->get_Id().raw();
        const bool isEngineOwned = texture->get_IsEngineOwned();
        RuntimeRenderDiagnostics::RecordAssetReleaseRequested("texture", textureId, "renderer=windows");
        RuntimeTextureResourceOwners.erase(owner);

        if (ownedResource->OwnerCount > 0) {
            --ownedResource->OwnerCount;
        }
        if (isEngineOwned && ownedResource->EngineOwnedOwnerCount > 0) {
            --ownedResource->EngineOwnedOwnerCount;
        }
        if (ownedResource->EngineOwnedOwnerCount == 0) {
            EngineOwnedTextureResourceIds.erase(textureId);
        }

        if (ownedResource->OwnerCount == 0) {
            for (auto resource = TextureResources.begin(); resource != TextureResources.end();) {
                if (resource->second.get() == ownedResource) {
                    EngineOwnedTextureResourceIds.erase(resource->first);
                    resource = TextureResources.erase(resource);
                } else {
                    ++resource;
                }
            }
        }

        RenderManager2D::ReleaseTexture(texture);
        RuntimeRenderDiagnostics::RecordAssetReleaseCompleted(
            "texture",
            textureId,
            "renderer=windows texture_resources=" + std::to_string(TextureResources.size()));
    }

    /// Releases one font asset previously materialized for the Windows renderer.
    void Win32RenderManager2D::ReleaseFont(FontAsset* font) {
        if (font == nullptr) {
            throw std::invalid_argument("Font asset must be provided for release.");
        }

        const std::string fontId = "font@" + std::to_string(reinterpret_cast<std::uintptr_t>(font));
        RuntimeRenderDiagnostics::RecordAssetReleaseRequested("font", fontId, "renderer=windows");
        RenderManager2D::ReleaseFont(font);
        RuntimeRenderDiagnostics::RecordAssetReleaseCompleted("font", fontId, "renderer=windows");
    }

    /// Flushes any deferred Windows runtime texture releases.
    void Win32RenderManager2D::FlushReleasedTextures() {
#if __has_include("ISystemTextBackend.hpp")
        if (SystemText && SystemText->HasRetiredTextures()) {
            // Text commands can retain raster identities across frames; invalidate before releasing retired wrappers.
            if (CommandListBuilder) CommandListBuilder->InvalidateTextCommandReuse();
            SystemText->FlushRetiredTextures();
        }
#endif
    }

    /// Uploads one validated RGBA8 rectangle into an existing Direct3D11 texture resource.
    void Win32RenderManager2D::UpdateTextureRegionCore(
        ::RuntimeTexture* texture,
        int32_t x,
        int32_t y,
        int32_t width,
        int32_t height,
        Array<uint8_t>* rgba8,
        int32_t sourceRowPitch) {
        HELENGINE_TRACY_DETAIL_GPU("Upload.TextureRegion/width=" + std::to_string(width) + "/height=" + std::to_string(height));
        if (texture == nullptr) {
            throw new ArgumentNullException("texture");
        }
        if (texture->get_IsDisposed()) {
            throw new InvalidOperationException("Cannot update a disposed Windows runtime texture.");
        }
        if (rgba8 == nullptr || rgba8->Data == nullptr) {
            throw new ArgumentNullException("rgba8");
        }

        auto owner = RuntimeTextureResourceOwners.find(texture);
        if (owner == RuntimeTextureResourceOwners.end() || owner->second == nullptr) {
            throw new ArgumentException("Runtime texture was not created by the Windows 2D renderer.", "texture");
        }

        Win32TextureResource* ownedResource = owner->second;
        if (ownedResource->Texture == nullptr) {
            throw new InvalidOperationException("Windows runtime texture does not own a texture resource.");
        }

        ID3D11DeviceContext* context = Bootstrap.GetDeviceContext();
        if (context == nullptr) {
            throw new InvalidOperationException("DirectX11 device context must exist before updating a texture region.");
        }

        D3D11_BOX region {};
        region.left = static_cast<UINT>(x);
        region.top = static_cast<UINT>(y);
        region.front = 0;
        region.right = static_cast<UINT>(x + width);
        region.bottom = static_cast<UINT>(y + height);
        region.back = 1;

        context->UpdateSubresource(
            ownedResource->Texture.Get(),
            0,
            &region,
            rgba8->Data,
            static_cast<UINT>(sourceRowPitch),
            0);
    }

    /// Releases Windows renderer-owned 2D resources.
    void Win32RenderManager2D::Dispose() {
#if __has_include("ISystemTextBackend.hpp")
        set_SystemTextBackend(nullptr);
        if (CommandListBuilder) CommandListBuilder->set_SystemTextBackend(nullptr);
        SystemText.reset();
#endif
        ShaderCompilation.reset();
        PipelinePrepared=false;
        RenderManager2D::Dispose();

        while (!RuntimeTextureResourceOwners.empty()) {
            auto owner = RuntimeTextureResourceOwners.begin();
            RuntimeTexture* runtimeTexture = owner->first;
            Win32TextureResource* ownedResource = owner->second;
            const std::string textureId = runtimeTexture->get_Id().raw();
            const bool isEngineOwned = runtimeTexture->get_IsEngineOwned();
            RuntimeTextureResourceOwners.erase(owner);

            if (ownedResource != nullptr) {
                if (ownedResource->OwnerCount > 0) {
                    --ownedResource->OwnerCount;
                }
                if (isEngineOwned && ownedResource->EngineOwnedOwnerCount > 0) {
                    --ownedResource->EngineOwnedOwnerCount;
                }
                if (ownedResource->EngineOwnedOwnerCount == 0) {
                    EngineOwnedTextureResourceIds.erase(textureId);
                }
                if (ownedResource->OwnerCount == 0) {
                    for (auto resource = TextureResources.begin(); resource != TextureResources.end();) {
                        if (resource->second.get() == ownedResource) {
                            EngineOwnedTextureResourceIds.erase(resource->first);
                            resource = TextureResources.erase(resource);
                        } else {
                            ++resource;
                        }
                    }
                }
            }

            RenderManager2D::ReleaseTexture(runtimeTexture);
        }

        TextureResources.clear();
        EngineOwnedTextureResourceIds.clear();
        QuadVertexBuffer.Reset();
        QuadVertexCapacity = 0;
        QuadVertexCursor = 0;
        QuadInputLayout.Reset();
        QuadVertexShader.Reset();
        QuadPixelShader.Reset();
        FontClearTypePixelShader.Reset();
        FontGrayscalePixelShader.Reset();
        FontClearTypeBlendState.Reset();
        RoundedRectVertexShader.Reset();
        RoundedRectPixelShader.Reset();
        TextureSamplerState.Reset();
        AlphaBlendState.Reset();
        PremultipliedDestinationBlendState.Reset();
        RasterizerState.Reset();
        MultisampleRasterizerState.Reset();
        DepthStencilState.Reset();
        WhiteTexture.Reset();
        WhiteShaderResourceView.Reset();
        RoundedRectConstantBuffer.Reset();
        OutputEncodingBuffer.Reset();
        ClipRectStack.clear();
        CommandListBuilder.reset();
        HasActiveViewport = false;
        HasActiveClipRect = false;
    }

    /// Accepts a sprite draw request without issuing backend rendering yet.
    void Win32RenderManager2D::DrawSprite(ISpriteDrawable2D* sprite) {
        if (sprite == nullptr || sprite->get_Parent() == nullptr || !sprite->get_Parent()->get_IsHierarchyEnabled()) {
            return;
        }

        if (!HasWritten2DSummary) {
            Logged2DSpriteCount++;
        }

        RuntimeTexture* texture = sprite->get_Texture();
        if (texture == nullptr) {
            return;
        }

        ID3D11ShaderResourceView* textureView = ResolveTextureResourceView(texture);
        if (textureView == nullptr) {
            return;
        }

        const SpriteQuad2D quad = Batch2DGeometry::ResolveSpriteQuad(sprite);
        if (!HasWritten2DDraw) {
            AppendRenderDiagnosticsLine("2d.draw_sprite top_left="
                + std::to_string(quad.TopLeft.X.ToDouble()) + "," + std::to_string(quad.TopLeft.Y.ToDouble()));
            HasWritten2DDraw = true;
        }
        DrawSpriteQuad(textureView, quad, sprite->get_SourceRect(), sprite->get_Color(),sprite->get_Texture()->get_IsPremultipliedAlpha());
    }

    /// Returns whether runtime font atlases support independent RGB coverage and grayscale fallback.
    bool Win32RenderManager2D::get_SupportsRgbFontCoverage() {
        return true;
    }

    /// Draws glyphs with subpixel coverage on opaque surfaces and grayscale on transparent surfaces.
    void Win32RenderManager2D::DrawText(ITextDrawable2D* text) {
        if (text == nullptr || text->get_Parent() == nullptr || !text->get_Parent()->get_IsHierarchyEnabled()) {
            return;
        }

        if (!HasWritten2DSummary) {
            Logged2DTextCount++;
        }

        FontAsset* font = text->get_Font();
        if (font == nullptr || font->get_Texture() == nullptr || font->get_Characters() == nullptr) {
            if (!HasWritten2DSummary) {
                Logged2DTextEarlyReturnCount++;
            }
            return;
        }

        ID3D11ShaderResourceView* textureView = ResolveTextureResourceView(font->get_Texture());
        if (textureView == nullptr) {
            if (!HasWritten2DSummary) {
                Logged2DTextEarlyReturnCount++;
            }
            return;
        }

        HeCppString value = text->get_Text();
        if (value.empty()) {
            if (!HasWritten2DSummary) {
                Logged2DTextEarlyReturnCount++;
            }
            return;
        }

        const float3 position = text->get_Parent()->get_Position();
        const double baseX = std::round(position.X.ToDouble());
        const double fontScale = std::max(static_cast<double>(text->get_FontScale()), 0.0001);
        const bool allowClearType = std::abs(fontScale - 1.0) < 0.00001;
        const double baseY = std::round(position.Y.ToDouble());
        const double lineHeight = std::max(static_cast<double>(font->get_LineHeight()) * fontScale, 1.0);
        const float spaceWidth = font->get_FontInfo() != nullptr ? font->get_FontInfo()->get_SpaceWidth() : 0.0f;
        double offsetX = 0.0;
        double offsetY = 0.0;

        for (char16_t character : he_cpp_string_chars(value)) {
            if (character == '\n') {
                offsetY += lineHeight;
                offsetX = 0.0;
                continue;
            }

            if (character == ' ') {
                offsetX += spaceWidth * fontScale;
                continue;
            }

            FontChar glyph;
            if (!font->get_Characters()->TryGetValue(character, glyph)) {
                continue;
            }

            RuntimeTexture* pageTexture = font->ResolvePageTexture(glyph.PageIndex);
            if (pageTexture == nullptr) { throw std::runtime_error("Font glyph has no resident atlas after resolution."); }
            textureView = ResolveTextureResourceView(pageTexture);
            if (textureView == nullptr) { throw std::runtime_error("Font atlas upload has no shader resource view."); }
            const bool rgbFontCoverage = pageTexture->get_UsesRgbFontCoverage();
            const float atlasWidth = static_cast<float>(pageTexture->get_Width());
            const float atlasHeight = static_cast<float>(pageTexture->get_Height());
            const float4 sourceRect = glyph.SourceRect;
            const float glyphWidth = static_cast<float>(sourceRect.Z * atlasWidth * fontScale);
            const float glyphHeight = static_cast<float>(sourceRect.W * atlasHeight * fontScale);
            const bool snapSubpixels = rgbFontCoverage && allowClearType && !ActiveRenderTarget && AlphaMode == Win32RenderAlphaMode::Straight;
            const float drawX = static_cast<float>(snapSubpixels ? std::round(baseX + offsetX) : baseX + offsetX);
            const double glyphY = baseY + std::round(offsetY) + (glyph.OffsetY * fontScale);
            const float drawY = static_cast<float>(snapSubpixels ? std::round(glyphY) : glyphY);
            if (!HasWritten2DDraw) {
                AppendRenderDiagnosticsLine(
                    "2d.draw_text glyph pos="
                    + std::to_string(drawX) + ","
                    + std::to_string(drawY)
                    + " size="
                    + std::to_string(glyphWidth) + ","
                    + std::to_string(glyphHeight));
                HasWritten2DDraw = true;
            }
            DrawTexturedQuad(textureView, drawX, drawY, glyphWidth, glyphHeight, sourceRect, text->get_Color(), rgbFontCoverage, allowClearType);

            const double advance = glyph.AdvanceWidth > 0.0f ? glyph.AdvanceWidth * fontScale : glyphWidth;
            offsetX += advance;
        }
    }

    /// Accepts a rounded-rectangle draw request without issuing backend rendering yet.
    void Win32RenderManager2D::DrawRoundedRect(IRoundedRectDrawable2D* shape) {
        if (shape == nullptr || shape->get_Parent() == nullptr || !shape->get_Parent()->get_IsHierarchyEnabled()) {
            return;
        }

        if (!HasWritten2DSummary) {
            Logged2DRectCount++;
        }

        int2 size = shape->get_Size();
        if (size.X <= 0 || size.Y <= 0) {
            return;
        }
        const float3 position = shape->get_Parent()->get_Position();
        const float width = static_cast<float>(size.X);
        const float height = static_cast<float>(size.Y);
        if (!HasWritten2DDraw) {
            AppendRenderDiagnosticsLine(
                "2d.draw_rect pos="
                + std::to_string(position.X.ToDouble()) + ","
                + std::to_string(position.Y.ToDouble())
                + " size="
                + std::to_string(width) + ","
                + std::to_string(height));
            HasWritten2DDraw = true;
        }
        DrawRoundedRectSdf(
            float4(position.X, position.Y, width, height),
            shape->get_Radius().ToSingle(),
            shape->get_BorderThickness().ToSingle(),
            shape->get_FillColor(),
            shape->get_BorderColor(),
            static_cast<int32_t>(shape->get_Corners()));
    }
#endif
#if __has_include("RenderManager2D.hpp")
    /// Changes only the output surface and per-view composition state; all uploaded assets stay on one device.
    void Win32RenderManager3D::SelectOutputWindow(intptr_t windowHandle, DirectX11Bootstrap& output, Win32RenderAlphaMode alphaMode, Win32OverlayBackground background) {
        if (!IsAlphaModeConfigured || output.GetDevice() != Bootstrap.GetDevice()) {
            throw std::logic_error("Output selection requires an initialized renderer and a shared DirectX11 device.");
        }
        output.RefreshOutputColorState();
        SelectRenderWindow(windowHandle);
        OutputBootstrap = &output;
        AlphaMode = alphaMode;
        OverlayBackground = background;
        RenderManager2DBridge->SelectOutputWindow(output, alphaMode, background);
    }

    /// Selects a shared-device 2D surface and restores its blend state before the next view's 3D pass.
    void Win32RenderManager2D::SelectOutputWindow(DirectX11Bootstrap& output, Win32RenderAlphaMode alphaMode, Win32OverlayBackground background) {
        if (!IsAlphaModeConfigured || output.GetDevice() != Bootstrap.GetDevice()) {
            throw std::logic_error("Output selection requires an initialized renderer and a shared DirectX11 device.");
        }
        output.RefreshOutputColorState();
        OutputBootstrap = &output;
        AlphaMode = alphaMode;
        BindOutputEncoding();
        EnsureBlendStates();
        Bootstrap.GetDeviceContext()->OMSetBlendState(alphaMode == Win32RenderAlphaMode::Premultiplied
            ? PremultipliedDestinationBlendState.Get() : AlphaBlendState.Get(), nullptr, 0xFFFFFFFFu);
    }

#endif

}














