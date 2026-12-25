#include "platform/windows/directx11/directx11_static_batch_queue.hpp"
#include "platform/windows/directx11/directx11_static_mesh_batch.hpp"
#pragma once
#include "platform/windows/win32/win32_frame_readiness.hpp"
#include "platform/windows/win32/win32_material_rasterizer_state.hpp"
#include "platform/windows/win32/win32_material_output_state.hpp"
#include "platform/windows/services/win32_system_text_backend.hpp"

#ifdef DrawText
#undef DrawText
#endif

#include "platform/windows/directx11/directx11_material_binding_cache.hpp"
#include "platform/windows/directx11/directx11_constant_data_pool.hpp"
#include "platform/windows/directx11/directx11_composed_frame_cache.hpp"
#include "platform/windows/directx11/directx11_prepared_material.hpp"
#include <d3d11.h>
#include <wrl/client.h>

#include <DirectXMath.h>
#include <array>
#include <cstddef>
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#ifdef HELENGINE_VOXEL_GI
#include "platform/windows/win32/win32_scene_gi.hpp"
#endif

#include "platform/windows/win32/win32_overlay_background.hpp"
#include "platform/windows/win32/win32_render_alpha_mode.hpp"
#include "platform/windows/win32/win32_camera_toon_pass.hpp"
#include "platform/windows/win32/win32_scene_ssgi.hpp"
#include "platform/windows/win32/win32_scene_ink.hpp"
#include "platform/windows/win32/win32_shadow_cascade_fitter.hpp"
#ifdef HELENGINE_LIGHTMAP
#include "platform/windows/win32/win32_scene_lightmap.hpp"
#endif

#if __has_include("RenderManager2D.hpp")
#include "MaterialTextureSampling.hpp"
#include "RenderTarget.hpp"
#include "ITextureReadbackOperation.hpp"
class LightComponent;
class DirectionalLightComponent;
class SpotLightComponent;
class PointLightComponent;
class RenderCommandListBuilder2D;
class RenderCommandList2D;

#include "Core.hpp"
#include "int4.hpp"
#include "FontAsset.hpp"
#include "ICamera.hpp"
#include "IRenderVisitor2D.hpp"
#include "IDrawable3D.hpp"
#include "IRenderVisitor3D.hpp"
#include "IRoundedRectDrawable2D.hpp"
#include "IShaderRenderManager3D.hpp"
#include "ISpriteDrawable2D.hpp"
#include "ITextDrawable2D.hpp"
#include "MaterialAsset.hpp"
#include "MaterialLayout.hpp"
#include "ModelAsset.hpp"
#include "RenderManager2D.hpp"
#include "RenderManager3D.hpp"
#include "ShaderAsset.hpp"
#include "ShaderStage.hpp"
#include "ShaderMaterialAsset.hpp"
#include "RuntimeMaterial.hpp"
#include "ShaderRuntimeMaterial.hpp"
#include "RuntimeModel.hpp"
#include "RuntimeTexture.hpp"
#include "TextureAsset.hpp"
#include "float4x4.hpp"
#include "SpriteQuad2D.hpp"
#endif

namespace helengine::windows {
    class DirectX11Bootstrap;
    class Win32RenderManager2D;
    class Win32CameraTemporalPass;

#if __has_include("RenderManager2D.hpp")
    /// Stores one uploaded mesh resource that can be drawn by the Windows DirectX11 bridge.
    class Win32RuntimeModel : public RuntimeModel {
    public:
        /// <summary>Uses the renderer's immediate context while the model belongs to that renderer.</summary>
        ID3D11DeviceContext* UploadContext = nullptr;

        /// <summary>Streams sampled positions and normals without changing the UV or index layout.</summary>
        bool TryUpdateSkinnedVertices(ModelAsset* pose) override;

#ifdef HELENGINE_VOXEL_GI
        /// <summary>Retains immutable upload geometry only when the optional transport module is compiled.</summary>
        std::shared_ptr<Win32SceneGiMesh> GiMesh;
#endif
#ifdef HELENGINE_LIGHTMAP
        /// <summary>Retains original positions, normals, UV0 and element order independently from voxel transport.</summary>
        std::shared_ptr<hellm::Mesh> LightmapMesh;
#endif
        /// <summary>Retains immutable source vertices for static batch rebuilding without readback.</summary>
        std::shared_ptr<DirectX11StaticMeshSource> StaticGeometry;

        /// Stores the GPU vertex buffer built from the packaged mesh.
        Microsoft::WRL::ComPtr<ID3D11Buffer> VertexBuffer;

        /// Stores the GPU index buffer when the mesh uses indexed drawing.
        Microsoft::WRL::ComPtr<ID3D11Buffer> IndexBuffer;

        /// Stores the number of vertices referenced by the mesh.
        UINT VertexCount = 0;

        /// Stores the number of indices referenced by the mesh.
        UINT IndexCount = 0;

        /// Stores the DirectX index-buffer format for indexed draws.
        DXGI_FORMAT IndexFormat = DXGI_FORMAT_UNKNOWN;

        /// Stores the number of native bytes retained by the uploaded vertex buffer.
        std::size_t VertexBufferBytes = 0;

        /// Stores the number of native bytes retained by the uploaded index buffer.
        std::size_t IndexBufferBytes = 0;

        /// Stores the estimated source CPU bytes consumed by authored vertex arrays before upload.
        std::size_t SourceVertexBytes = 0;

        /// Stores the estimated source CPU bytes consumed by authored index arrays before upload.
        std::size_t SourceIndexBytes = 0;
    };

    /// Stores one compiled shader pair and matching input layout for a Windows material.
    class Win32ShaderResource {
    public:
        /// Stores the compiled vertex shader.
        Microsoft::WRL::ComPtr<ID3D11VertexShader> VertexShader;

        /// Stores the compiled pixel shader.
        Microsoft::WRL::ComPtr<ID3D11PixelShader> PixelShader;

        /// Stores the input layout matched to the shader vertex signature.
        Microsoft::WRL::ComPtr<ID3D11InputLayout> InputLayout;
    };

    /// Stores one uploaded texture resource that can be bound by a Windows material.
    class Win32TextureResource {
    public:
#ifdef HELENGINE_LIGHTMAP
        /// <summary>Retains exact linear UNORM diffuse samples for offline transport, including opacity validation.</summary>
        std::vector<uint8_t> LightmapRgba;
#endif
        /// Stores the GPU texture backing the uploaded asset.
        Microsoft::WRL::ComPtr<ID3D11Texture2D> Texture;

        /// Stores the shader resource view used for sampling.
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ShaderResourceView;

        /// Owns optional camera color attachment, absent for ordinary uploaded textures.
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> TargetView;
        /// Owns optional retained camera depth/stencil storage.
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> DepthView;
        /// Enables mip generation only after camera writes finish.
        bool GenerateMips = false;
        /// Distinguishes internal linear HDR color caches from authored SDR image/paint targets.
        bool LinearHdrColor = false;

        /// Stores the dimensions of the canonical resource for duplicate-id validation.
        int32_t Width = 0;

        /// Stores the dimensions of the canonical resource for duplicate-id validation.
        int32_t Height = 0;

        /// Counts live runtime texture owners that share this native resource.
        std::size_t OwnerCount = 0;

        /// Counts live engine-owned runtime texture owners that share this native resource.
        std::size_t EngineOwnedOwnerCount = 0;
    };

    /// Provides a minimal native 3D renderer bridge that draws all cameras onto the main back buffer in draw order.
    class Win32RenderManager3D : public RenderManager3D, public IRenderVisitor3D, public IShaderRenderManager3D {
    public:
        /// Selects a window's output surface and alpha contract on the same device before drawing that view.
        void SelectOutputWindow(intptr_t windowHandle, DirectX11Bootstrap& output, Win32RenderAlphaMode alphaMode, Win32OverlayBackground background);

        /// Creates the native renderer bridge for one DirectX11 bootstrap and its shared active 2D renderer.
        Win32RenderManager3D(DirectX11Bootstrap& bootstrap, Win32RenderManager2D& renderManager2D);
#if __has_include("PaintMaterialLayoutFactory.hpp")
        /// <summary>Registers generic GPU-painted paper using the existing authored-material pipeline and fixed portable layout.</summary>
        RuntimeMaterial* CreatePaintingMaterial(std::span<const uint8_t> vertex,std::span<const uint8_t> pixel);
#endif
        /// Creates a single-sample transparent camera target owned by the normal texture registry.
        RenderTarget* CreateRenderTarget(int32_t width, int32_t height) override;
        /// Creates a complete filterable mip chain for perspective layer inspection.
        RenderTarget* CreateMipmappedRenderTarget(int32_t width, int32_t height) override;
#if __has_include("PaintMaterialLayoutFactory.hpp")
        /// Registers the initialized painting shader pair for transparent layer materials.
        void RegisterTextureLayerShaders(std::span<const uint8_t> vertex, std::span<const uint8_t> pixel);
        /// Creates a two-sided transparent instance borrowing an existing premultiplied texture.
        RuntimeMaterial* CreateTextureLayerMaterial(RuntimeTexture* texture) override;
#endif
        /// <summary>Destroys Windows-only camera resources without exposing SDK types through portable engine headers.</summary>
        ~Win32RenderManager3D() override;
        /// Releases a retained pass synchronously with camera removal, preventing pointer-reuse cache collisions.
        void ReleaseCameraColorCache(ICamera* camera) override;

        /// Applies the back-buffer alpha mode and the overlay background once at startup, before the first Draw.
        /// Straight keeps today's clears and the inherited 3D blend state byte for byte; Premultiplied premultiplies
        /// the clears (or clears to fully transparent for the transparent background) and binds the 2D bridge's
        /// premultiplied-destination src-over blend state at the start of each camera's 3D pass.
        /// <param name="alphaMode">How the back buffer's alpha channel is treated.</param>
        /// <param name="overlayBackground">How premultiplied clears resolve their color; ignored in Straight mode.</param>
        /// <exception cref="std::logic_error">Thrown when the alpha mode was already configured.</exception>
        void ConfigureAlphaMode(Win32RenderAlphaMode alphaMode, Win32OverlayBackground overlayBackground);

        /// Enables validated viewport-local toon shading for one live camera, or explicitly removes its registration.
        void ConfigureCameraToon(ICamera* camera, bool enabled, float outsidePixels, float insidePixels, int bands);
        /// Presents one isolated object layer inside a screen rectangle using a shared source lens, lights and style.
        void ConfigureCameraOutputCrop(ICamera* camera, ICamera* source, const D3D11_RECT& rectangle);
        /// Seeds a camera's depth from a same-projection opaque geometry queue without copying its color or contours.
        void ConfigureCameraDepthOccluder(ICamera* camera, ICamera* occluder);

        /// <summary>Configures optional shared-device DLSS and the measured GPU budget without changing output dimensions.</summary>
        void ConfigureDlss(int mode,bool dynamicResolution,double gpuBudgetMilliseconds);
        /// <summary>Opts one scene camera into its own independent temporal and alpha history.</summary>
        void ConfigureCameraDlss(ICamera* camera,bool enabled);
        /// <summary>Registers a native-resolution 3D subtree; its geometry still uses camera projection and scene occlusion.</summary>
        void ConfigureNativeResolutionEntity(Entity* entity,bool enabled);
        /// <summary>Reports disabled, successfully evaluated, unavailable or warming-up DLSS without claiming a spatial resize is DLSS.</summary>
        int GetDlssStatus() const;
        /// <summary>Returns the last primary scene viewport's rendered width/height and output width/height; zero means no completed scene pass.</summary>
        ::int4 GetSceneRenderResolution() const;
        /// Reports the measured GPU work of all output windows, without deriving it from FPS.
        double GetGpuRenderMilliseconds() const;

        /// Configures independent effects on an already registered camera; legacy registration defaults remain unchanged.
        void ConfigureCameraToonEffects(ICamera* camera, const CameraToonEffectsConfiguration& configuration);

        /// Configures the dedicated Glass selection camera without changing ordinary scene contours.
        void ConfigureCameraSelection(ICamera* camera, int rgb, float radius, float left, float top, float right, float bottom);


        /// Registers per-camera material styling; outlineOnly emits transparent contours without a visible surface.
        /// Updates an opted-in material's UV-space resin capsule without creating a scene light.
        void ConfigureCameraResinLamp(ICamera* camera, RuntimeMaterial* material, float x, float y, float brightness, float aspect);
        void ConfigureCameraToonMaterialEffects(ICamera* camera, RuntimeMaterial* material, float reflectivity, float bloomWeight, bool pearlSurface = false, bool toonSurface = false, float outlineScale = 1.0f, float metallic = 0.0f, bool outlineOnly = false, float resinStrength = 0.0f);

        /// Uploads explicit RGBA wallpaper pixels and generates filtered environment mips on the render thread.
        void SetCameraToonEnvironment(ICamera* camera, uint32_t width, uint32_t height, const uint8_t* rgbaBytes, std::size_t byteCount);

        /// Releases camera targets, owned environment and all borrowed material identities; repeated removal is harmless.
        void ClearCameraToon(ICamera* camera);

        /// Shares directional shadow casters between two explicitly paired scene cameras.
        void ConfigureCameraShadowPeer(ICamera* camera, ICamera* peer);

#ifdef HELENGINE_VOXEL_GI
        /// <summary>Configures one camera-independent volume and an explicitly borrowed scene and sunlight source.</summary>
        void ConfigureSceneGi(Core* owner, DirectionalLightComponent* sun, const helgi::Config& config, std::uint32_t workItems);
        /// <summary>Registers original output cameras and reads mutually exclusive sphere/indirect-only zero/one launch flags.</summary>
        void ConfigureSceneGiDebugCameras(ICamera* mainCamera,ICamera* glassCamera);
        /// <summary>Unbinds and releases the optional scene field before its borrowed scene or sun is destroyed.</summary>
        void ClearSceneGi();
#endif

#ifdef HELENGINE_LIGHTMAP
        /// <summary>Exports a frozen initialized scene or loads a matching saved lightmap for the two specified cameras.</summary>
        void ConfigureSceneLightmap(Core* owner,DirectionalLightComponent* sun,ICamera* mainCamera,ICamera* glassCamera,const std::string& path,bool exportMode,const hellm::ProbeSettings& probe={});
        /// <summary>Checks that both authored scene cameras assign the same immutable metallic transport weight.</summary>
        float GetSceneLightmapMetallic(ICamera* mainCamera,ICamera* glassCamera,RuntimeMaterial* material) const;
        /// <summary>Unbinds all lightmap resources before borrowed scene sources are destroyed.</summary>
        void ClearSceneLightmap();
#endif

        /// <summary>Explicitly selects realtime ink, two authored directional sources and a camera-independent raster reflection volume.</summary>
        void ConfigureSceneInk(Core* owner,DirectionalLightComponent* sun,DirectionalLightComponent* moon,ICamera* firstCamera,ICamera* secondCamera,const Win32SceneInkConfiguration& configuration);
        /// <summary>Updates the live artistic palette and authored volume without switching rendering profiles.</summary>
        void UpdateSceneInk(const Win32SceneInkConfiguration& configuration);
        /// <summary>Unbinds realtime resources and releases borrowed scene identities before their lifetime ends.</summary>
        void ClearSceneInk();

        /// <summary>Registers one shared capture for the union of two synchronized 3D cameras and disables voxel transport.</summary>
        void ConfigureSceneSsgi(Core* owner, DirectionalLightComponent* sun, ICamera* firstCamera, ICamera* secondCamera, bool indirectOnly);
        /// <summary>Releases the shared field and borrowed scene identities before their scene or cameras are destroyed.</summary>
        void ClearSceneSsgi();

        /// Returns the number of uploaded texture resources currently cached by the Windows bridge.
        std::size_t GetTextureResourceCount() const;

        /// Returns the number of compiled material shader resources currently cached by the Windows bridge.
        std::size_t GetMaterialShaderResourceCount() const;

        /// Returns the number of authored material constant buffers currently cached by the Windows bridge.
        std::size_t GetMaterialConstantBufferCount() const;

        /// Returns the number of uploaded runtime models currently retaining native vertex or index buffers.
        std::size_t GetModelBufferCount() const;

        /// Returns the total native bytes currently retained by uploaded model vertex buffers.
        std::size_t GetModelVertexBufferBytes() const;

        /// Returns the total native bytes currently retained by uploaded model index buffers.
        std::size_t GetModelIndexBufferBytes() const;

        /// Returns the total native bytes currently retained by authored material constant buffers.
        std::size_t GetMaterialConstantBufferBytes() const;

        /// Builds a GPU-ready runtime model from raw mesh asset metadata.
        RuntimeModel* BuildModelFromRaw(ModelAsset* data) override;

        /// Builds a shader-backed runtime material from one packaged raw material asset path.
        RuntimeMaterial* BuildMaterialFromRawAsset(ContentManager* assetContentManager, HeCppString materialAssetPath) override;

        /// Builds a runtime material placeholder that keeps the packaged material identity.
        RuntimeMaterial* BuildMaterialFromRaw(ShaderMaterialAsset* materialAsset, ShaderAsset* shaderAsset) override;

        /// Returns the shader compile target consumed by the Windows DirectX11 bridge.
        ShaderCompileTarget get_ShaderCompileTarget() override;

        /// Invalidates cached shader resources that were built from one shader asset.
        void InvalidateShaderResources(HeCppString shaderAssetId, ShaderAsset* shaderAsset) override;

        /// Releases one runtime model previously created by the Windows renderer.
        void ReleaseModel(RuntimeModel* model) override;

        /// Releases one runtime material previously created by the Windows renderer.
        void ReleaseMaterial(RuntimeMaterial* material) override;

        /// Flushes any deferred Windows runtime asset releases.
        void FlushReleasedAssets() override;

        /// Releases Windows renderer-owned 3D resources.
        void Dispose() override;

        /// Draws every registered camera to the Windows back buffer in camera order.
        void Draw() override;
        /// Reports whether the selected output completed its camera draws without waiting on required shaders.
        bool IsOutputReady() const;
        /// Counts submitted 3D surface draws for the latest camera pass, excluding clears and cached image copies.
        int32_t get_LastDrawCallCount() override { return LastSurfaceDrawCalls; }


        /// Draws one queued mesh for the currently active camera.
        void Visit(IDrawable3D* drawable) override;

    private:
        /// <summary>Owns explicit realtime ink resources independently of all legacy transport profiles.</summary>
        std::unique_ptr<Win32SceneInk> SceneInk;
        /// <summary>Borrows the authoritative scene and clock until explicit ink teardown.</summary>
        Core* InkOwner=nullptr;
        /// <summary>Borrows the live sunlight source without constructing or orienting scene entities.</summary>
        DirectionalLightComponent* InkSun=nullptr;
        /// <summary>Borrows the live moonlight source and respects its authored enabled and shadow flags.</summary>
        DirectionalLightComponent* InkMoon=nullptr;
        /// <summary>Borrows the primary room camera for shared shadow projection and capture material eligibility.</summary>
        ICamera* InkFirstCamera=nullptr;
        /// <summary>Borrows the second room layer camera without changing its queue or presentation state.</summary>
        ICamera* InkSecondCamera=nullptr;
        /// <summary>Suppresses baked resources and recursive reflections while scene capture visits actual drawables.</summary>
        bool InkCaptureActive=false;
        /// <summary>Reuses one directional depth capture per authoritative scene update across both windows.</summary>
        double LastInkShadowSeconds=-1;
        /// <summary>Invalidates shared shadow reuse when the dominant enabled source changes.</summary>
        DirectionalLightComponent* LastInkShadowLight=nullptr;
        /// <summary>Rate-limits explicit work-budget host events to once per second.</summary>
        double LastInkBudgetSeconds=-1;
        /// <summary>Counts actual directional depth submissions for live budget diagnostics.</summary>
        uint64_t InkShadowDraws=0;
        /// <summary>Uses the immutable engine numeric policy while fitting native ink geometry.</summary>
        using InkShadowFitter = Win32ShadowCascadeFitter<Real, RealMath>;
        /// <summary>Retains shared projection extents and depth slices across scene updates.</summary>
        InkShadowFitter::Result InkShadowCascades{};
        /// <summary>Retains the two Real-valued world-to-clip matrices used by the depth submissions.</summary>
        std::array<::float4x4,2> InkShadowMatrices;
        /// <summary>Retains eligible enabled drawables once for both depth submissions.</summary>
        std::vector<IDrawable3D*> InkShadowCasters;
        /// <summary>Reuses gathered Real-valued model boxes without allocating a scene-sized array each frame.</summary>
        std::vector<InkShadowFitter::Geometry> InkShadowGeometry;
        /// <summary>Tracks the allocated atlas width; ink uses two horizontal 1024-square tiles.</summary>
        UINT ShadowMapEdge=2048;
        /// <summary>Tracks atlas height independently from the legacy square shadow map width.</summary>
        UINT ShadowMapHeight=2048;
        /// <summary>Fits both original output-camera receiver unions before the shared scene depth capture.</summary>
        void BuildInkShadowCascades(DirectionalLightComponent* light);
        /// <summary>Captures no more than one due room cubemap face without changing any original camera queue.</summary>
        bool UpdateSceneInkCapture();
        /// <summary>Returns only the two explicit enabled directional lights, preserving their original scene identities.</summary>
        std::vector<LightComponent*> SnapshotInkLights() const;
        /// <summary>Atomically replaces directional depth resources when the selected profile changes its budget.</summary>
        void ResizeDirectionalShadowMap(UINT edge,UINT height);
        /// <summary>Builds a finite perspective shadow matrix from an authored spot cone.</summary>
        ::float4x4 BuildSpotShadowViewProjection(SpotLightComponent* light) const;
        /// <summary>Captures the lower atlas rows using explicit camera ownership and caster layers.</summary>
        void RenderLocalShadows(ICamera* camera,const std::vector<LightComponent*>& lights,bool clearAtlas,uint16_t casterLayers);
        /// <summary>Builds one of six point-light perspectives using the shared receiver face convention.</summary>
        ::float4x4 BuildPointShadowViewProjection(PointLightComponent* light,unsigned face) const;


        /// <summary>Owns one HDR capture and irradiance result shared across the paired presentation outputs.</summary>
#ifdef HELENGINE_LIGHTMAP
        /// <summary>Owns immutable snapshot and shared atlas state independently from dynamic GI.</summary>
        std::unique_ptr<Win32SceneLightmap> SceneLightmap;
        /// <summary>Borrows the camera whose current geometry queue consumes optional baked irradiance.</summary>
        ICamera* CurrentLightmapCamera=nullptr;
#endif
        std::unique_ptr<Win32SceneSsgi> SceneSsgi;
        /// <summary>Borrows the explicitly registered scene until ClearSceneSsgi.</summary>
        Core* SsgiOwner=nullptr;
        /// <summary>Borrows the existing authored sunlight without creating additional scene lighting.</summary>
        DirectionalLightComponent* SsgiSun=nullptr;
        /// <summary>Borrows the authoritative projection camera.</summary>
        ICamera* SsgiFirstCamera=nullptr;
        /// <summary>Borrows the second synchronized camera whose layer eligibility joins the shared source.</summary>
        ICamera* SsgiSecondCamera=nullptr;
        /// <summary>Enables raw indirect-only luminance on actual 3D receivers.</summary>
        bool SsgiIndirectOnly=false;
        /// <summary>Overrides geometry shading only while authoritative scene capture is being submitted.</summary>
        bool SsgiCaptureActive=false;
        /// <summary>Allows shared sampling only while either explicitly registered receiver camera is drawing.</summary>
        bool SsgiReceiverActive=false;
        /// <summary>Reuses exactly one completed source capture across output draws belonging to one scene update.</summary>
        double LastSsgiUpdateSeconds=-1;
        /// <summary>Tracks the source output extent to recapture correctly after resize.</summary>
        UINT SsgiSourceWidth=0;
        /// <summary>Tracks source height independently from the capped capture resolution.</summary>
        UINT SsgiSourceHeight=0;
        /// <summary>Captures eligible scene geometry once per update and reports asynchronous shader readiness.</summary>
        bool UpdateSceneSsgi();
        /// <summary>Resolves source camera viewport pixels using its actual named output layout, independent of current presentation.</summary>
        D3D11_VIEWPORT ResolveSceneSsgiViewport(ICamera* camera);
        /// <summary>Builds the existing camera projection without changing its pose, field of view or clipping planes.</summary>
        ::float4x4 BuildSceneViewProjection(ICamera* camera, const D3D11_VIEWPORT& viewport);
#ifdef HELENGINE_VOXEL_GI
        /// <summary>Owns one published transport field shared by every configured output and camera.</summary>
        std::unique_ptr<Win32SceneGi> SceneGi;
        /// <summary>Borrows the original opaque scene camera while the voxel diagnostic is enabled.</summary>
        ICamera* GiDebugMainCamera=nullptr;
        /// <summary>Borrows the original shell camera, whose 2D controls stay active while diagnostic 3D is omitted.</summary>
        ICamera* GiDebugGlassCamera=nullptr;
        /// <summary>Overrides material shading only while original camera queues build receiver visibility and usage.</summary>
        Win32SceneGiUsage* ActiveGiUsage=nullptr;
        /// <summary>Shares one complete camera-union usage capture between output draws in the same authoritative update.</summary>
        double LastGiUsageUpdateSeconds=-1;
        /// <summary>Invalidates reader usage whenever the complete published field changes.</summary>
        std::uint64_t LastGiUsageGeneration=0;
        /// <summary>Invalidates same-update reuse on camera transforms, viewport, enablement or coverage changes.</summary>
        std::array<float,44> LastGiUsageCameraState{};
        /// <summary>Retains exact layer masks without lossy float conversion.</summary>
        std::array<std::uint64_t,2> LastGiUsageLayers{};
        /// <summary>Builds the accepted-tap union from both original visible camera queues before diagnostic presentation.</summary>
        void UpdateSceneGiUsage();
#endif
        /// Resets for each output draw and remains false when any required camera pipeline is pending.
        Win32FrameReadiness OutputReadiness;
        int32_t LastSurfaceDrawCalls = 0;

        /// Owns opt-in resources by exact camera identity; ordinary cameras never enter the toon pipeline.
        std::unordered_map<ICamera*, std::unique_ptr<Win32CameraToonPass>> CameraToonPasses;
        /// Borrows lighting sources for object-only output rectangles; geometry visibility stays private.
        std::unordered_map<ICamera*, ICamera*> CameraCropSources;
        /// Borrows explicitly paired geometry queues until either camera is unregistered.
        std::unordered_map<ICamera*, ICamera*> CameraDepthOccluders;
        /// Suppresses all MRT writes while the occluding geometry fills the receiving camera's depth.
        Microsoft::WRL::ComPtr<ID3D11BlendState> DepthOccluderBlend;
        /// Identifies the bounded depth-only queue traversal, including material state changes.
        bool DepthOccluderActive = false;
        /// Draws the paired slab into the current camera's depth target before its visible objects.
        void RenderCameraDepthOccluder(ICamera* camera);
        /// Resolves an output crop to its authored lighting owner before choosing the scene ink path.
        bool UsesSceneInk(ICamera* camera) const;
        /// Keeps cropped geometry on the same ink shader path as its source camera.
        bool UsesSceneInkPass(const Win32CameraToonPass* pass) const;


        /// Borrows the registered helper only while its camera's mesh queue is executing.
        Win32CameraToonPass* ActiveToonPass = nullptr;

        /// Borrows paired cameras until their explicit effect registration is removed.
        std::unordered_map<ICamera*, ICamera*> CameraShadowPeers;

        /// Prevents a drawable visible in both paired queues from casting twice in one pass.
        std::unordered_set<IDrawable3D*> ActiveShadowCasters;

        /// Polls generic shader loading and creates the 3D pipeline once bytecode is ready; never waits.
        bool EnsurePipelineState();

        /// Owns generic background shader loading; never waits for workers during drawing or disposal.
        std::unique_ptr<DirectX11ShaderCompilation> ShaderCompilation;
        /// Retains pipeline initialization failures instead of retrying partially created GPU state.
        std::exception_ptr PipelineFailure;
        /// Becomes true only after every device object in this pipeline has been created.
        bool PipelinePrepared=false;



        /// Creates shadow device resources from the already completed common 3D shader batch.
        void InitializeShadowPipelineState(const DirectX11ShaderCompilation::Bytecodes& bytecodes);

        /// Creates the default sampler used by material texture bindings.
        void EnsureTextureSamplerState();

        /// Creates the opaque-white fallback texture used when one standard material omits an authored diffuse texture.
        void EnsureWhiteTextureFallbackResource();

        /// Creates the small debug-triangle vertex buffer used to validate the native draw pipeline.
        void EnsureDebugTriangleBuffer();

        /// Builds a shader resource from one packaged shader asset and material program selection.
        Win32ShaderResource BuildShaderResource(ShaderMaterialAsset* materialAsset, ShaderAsset* shaderAsset);

        /// Builds Direct3D input elements from the vertex signature exposed by a shader program.
        std::vector<D3D11_INPUT_ELEMENT_DESC> BuildInputElements(ShaderAsset* shaderAsset, HeCppString vertexProgram, HeCppString variant, std::vector<std::string>& semanticStorage);

        /// Resolves one shader binary for the requested shader program, stage, and variant.
        ShaderBinaryAsset* GetShaderBinary(ShaderAsset* shaderAsset, HeCppString programName, ShaderStage stage, HeCppString variant);

        /// Resolves the DirectX input format for one shader vertex element format string.
        DXGI_FORMAT ResolveVertexElementFormat(HeCppString format) const;

        /// Clears and renders one camera directly into the main back buffer.
        bool RenderCamera(ICamera* camera, bool clearColorBuffer);

        /// Copies the currently visible authored lights relevant to one camera into a render-ready list.
        std::vector<LightComponent*> SnapshotVisibleLights(ICamera* camera) const;

        /// Uploads the packed forward-light constant buffer used by built-in forward scene shaders.
        void PrepareForwardLightState(const std::vector<LightComponent*>& lights);

        /// Uploads the packed shadow constant buffer and bindings for the active directional shadow light.
        void PrepareShadowState(ICamera* camera, const std::vector<LightComponent*>& lights);

        /// Finds the first visible shadow-enabled directional light affecting the current camera.
        DirectionalLightComponent* FindPrimaryDirectionalShadowLight(const std::vector<LightComponent*>& lights);

        /// Renders the current scene depth from the active directional light into the shared shadow map.
        void RenderDirectionalShadowMap(ICamera* camera, DirectionalLightComponent* light);

        /// Draws one shadow-casting mesh into the active directional shadow map.
        void DrawDirectionalShadowCaster(IDrawable3D* drawable, ::float4x4& lightViewProjection);

        /// Returns whether one runtime material should contribute geometry to the directional shadow pass.
        bool ShouldMaterialCastShadows(RuntimeMaterial* material) const;

        /// Builds the light-space view-projection matrix used by the active directional shadow pass.
        ::float4x4 BuildDirectionalShadowViewProjection(ICamera* camera, DirectionalLightComponent* light) const;

        /// Draws one clip-space debug triangle to validate the native pipeline independently from scene transforms.
        void DrawDebugTriangle();

        /// Resolves the shader-backed runtime material required by the native DirectX11 material binding path.
        ShaderRuntimeMaterial* RequireShaderRuntimeMaterial(RuntimeMaterial* material);

        /// <summary>Applies authored culling to visible scene geometry while retaining two-sided shadows and UI.</summary>
        void ApplyMaterialRasterizer(RuntimeMaterial* material);

        /// <summary>Applies authored scene alpha/depth choices while preserving opaque toon geometry auxiliaries.</summary>
        void ApplyMaterialOutput(RuntimeMaterial* material);

        /// Applies material resources and validation, installing its shader only when the camera pass does not own it.
        void ApplyMaterial(RuntimeMaterial* material, bool bindShader);
        /// <summary>Collects fully compatible static drawables, leaving unsupported objects on the ordinary path.</summary>
        bool QueueStaticDrawable(IDrawable3D* drawable);
        /// <summary>Submits one indexed draw for each compatible opaque run before an ordering barrier.</summary>
        void FlushStaticDrawables();
        /// <summary>Begins a retained static batch traversal for one camera and shader pass.</summary>
        void BeginStaticDrawables(ICamera* camera,int pass);
        /// <summary>Flushes the last run and releases cached groups no longer visible in this traversal.</summary>
        void EndStaticDrawables();
        /// <summary>Owns independent retained batches for camera color, motion and native-resolution passes.</summary>
        std::unordered_map<ICamera*,std::unordered_map<int,DirectX11StaticBatchQueue>> StaticQueues;
        /// <summary>Borrows the queue active only during a camera's ordered traversal.</summary>
        DirectX11StaticBatchQueue* ActiveStaticQueue=nullptr;
        /// <summary>Overrides one representative draw with its retained combined geometry during flush.</summary>
        DirectX11StaticMeshBatch* SubmittedStaticBatch=nullptr;
        /// <summary>Counts source submesh draws replaced by combined submissions during the current shared frame.</summary>
        uint64_t StaticSourceDraws=0;
        /// <summary>Counts actual combined draw calls submitted during the current shared frame.</summary>
        uint64_t StaticBatchDraws=0;
        /// <summary>Counts geometry uploads performed by invalidated static batches during this output draw.</summary>
        uint64_t StaticBatchRebuilds=0;

        /// Applies authored material constant-buffer payloads for one runtime material while leaving engine-managed buffers untouched.
        void BindMaterialConstantBuffers(const DirectX11PreparedMaterial& material);

        /// Binds the resolved runtime material textures to the pixel shader slots consumed by the Windows forward path.
        void BindMaterialTextures(const DirectX11PreparedMaterial& material,bool painting=false,MaterialTextureSampling sampling=MaterialTextureSampling::Default);

        /// Resolves one runtime texture for the requested material binding name after applying parent-material inheritance.
        RuntimeTexture* ResolveMaterialTexture(ShaderRuntimeMaterial* material, HeCppString bindingName);

        /// Resolves an uploaded shader resource view for one runtime texture.
        ID3D11ShaderResourceView* ResolveTextureResourceView(RuntimeTexture* texture) const;

        /// Reuses exact immutable constant contents across materials, uploading only a previously unseen payload.
        std::shared_ptr<const Microsoft::WRL::ComPtr<ID3D11Buffer>> GetOrCreateMaterialConstantBuffer(int32_t slot, std::span<const uint8_t> data);

        /// Resolves material-owned bindings once per dependency change and publishes only completed preparation.
        const DirectX11PreparedMaterial& GetPreparedMaterial(ShaderRuntimeMaterial* material);

        /// Returns whether one constant-buffer binding is owned by the renderer instead of material-authored property data.
        static bool IsEngineManagedConstantBufferBinding(HeCppString bindingName);

        /// Returns whether one texture binding is owned by the renderer instead of material-authored property data.
        static bool IsEngineManagedTextureBinding(HeCppString bindingName);

        /// Resolves one unified material texture slot back to the native DirectX11 register index.
        static int32_t ResolveDirectX11TextureBindingSlot(int32_t unifiedSlot);

        /// Clears the back buffer to a solid fallback color when nothing else renders.
        void ClearBackBuffer(float red, float green, float blue, float alpha);

        /// Resolves the color a Premultiplied-mode clear writes: fully transparent (0,0,0,0) for the transparent
        /// overlay background, otherwise the requested straight color premultiplied as (r*a, g*a, b*a, a).
        /// <param name="color">The straight-alpha clear color requested by the camera or the fallback clear.</param>
        /// <returns>The premultiplied clear color.</returns>
        float4 ResolvePremultipliedClearColor(float4 color) const;

        /// Resolves a camera viewport against the current swap-chain size.
        D3D11_VIEWPORT ResolveViewport(ICamera* camera) const;

        /// Stores the DirectX11 bootstrap used for device access and presentation resources.
        DirectX11Bootstrap& Bootstrap;

        /// Borrows the active camera target only during its render pass; null selects the presentation surface.
        Win32TextureResource* ActiveRenderTarget = nullptr;
        /// Owns isolated color targets; each target includes a private depth attachment and is bounded by the renderer budget.
        std::unordered_map<ICamera*, RenderTarget*> ColorLayerTargets;
        /// Stores only successfully rendered generations; an interrupted pass is never reused.
        std::unordered_map<ICamera*, std::array<int64_t, 3>> ColorLayerRevisions;
        /// Total retained color/depth storage, capped at 64 MiB; excess passes render directly.
        uint64_t ColorLayerBytes = 0;
        /// Reserves a complete image before admitting optional per-camera images into the same budget.
        uint64_t CompositionReserveBytes = 0;
        /// Tracks the encoding shared by all retained camera allocations; changes retire them together.
        bool ColorCacheHdr = false;
        /// Invalidates retained authored white when Windows reference-white calibration changes.
        float ColorCacheWhiteScale = 1;
        /// Refreshes or composes one explicitly independent camera pass; false requests ordinary rendering.
        bool RenderCachedColorLayer(ICamera* camera, bool firstCamera);
        /// Owns a bounded exact copy of the complete primary SDR/HDR composition, excluding the live debug overlay.
        DirectX11ComposedFrameCache ComposedFrame;
        /// Reuses storage for ordered pre-render and post-render identities without allocating on stable frames.
        std::vector<uint64_t> CompositionKey, VerifiedCompositionKey;
        /// Builds an exact key only when every visible substantive pass has an explicit invalidation contract.
        bool BuildCompositionKey(List<ICamera*>* cameras, std::vector<uint64_t>& key);
        /// Borrows the current output color texture for one copy without retaining swapchain resources across frames.
        Microsoft::WRL::ComPtr<ID3D11Texture2D> GetCompositionOutput();
        /// Borrows the presentation surface selected for the current view; its device is shared with Bootstrap.
        DirectX11Bootstrap* OutputBootstrap;

        /// Stores how the back buffer's alpha channel is treated; initialized through ConfigureAlphaMode and selected explicitly for each shared-device view.
        Win32RenderAlphaMode AlphaMode = Win32RenderAlphaMode::Straight;

        /// Stores how Premultiplied-mode clears resolve their color; initialized through ConfigureAlphaMode and selected explicitly for each shared-device view.
        Win32OverlayBackground OverlayBackground = Win32OverlayBackground::Camera;

        /// Tracks whether ConfigureAlphaMode already ran, so rendering and output selection cannot start before initialization.
        bool IsAlphaModeConfigured = false;

        /// Stores the application's active 2D renderer without taking ownership of its lifetime.
        Win32RenderManager2D* RenderManager2DBridge;

        /// Stores the simple fixed vertex shader for the first Windows mesh pass.
        Microsoft::WRL::ComPtr<ID3D11VertexShader> VertexShader;

        /// Stores the simple fixed pixel shader for the first Windows mesh pass.
        Microsoft::WRL::ComPtr<ID3D11PixelShader> PixelShader;

        /// Stores the built-in constant buffer consumed by forward-light scene shaders.
        Microsoft::WRL::ComPtr<ID3D11Buffer> ForwardLightConstantBuffer;

        /// Stores the built-in constant buffer consumed by shadow-aware scene shaders.
        Microsoft::WRL::ComPtr<ID3D11Buffer> ShadowConstantBuffer;

        /// Stores the default sampler state used by material texture bindings.
        Microsoft::WRL::ComPtr<ID3D11SamplerState> TextureSamplerState;
        /// <summary>Owns the generic painting layout's explicit linear-clamp sampler independently of wrap-sampled authored materials.</summary>
        Microsoft::WRL::ComPtr<ID3D11SamplerState> PaintingSamplerState;
        /// Owns the root cloned by transparent layer instances, disposed with the renderer.
        ShaderRuntimeMaterial* TextureLayerRoot = nullptr;
        /// Caches the portable 16x repeat and clamp policies on the shared device.
        Microsoft::WRL::ComPtr<ID3D11SamplerState> RepeatAnisotropicSampler, ClampAnisotropicSampler;
        /// Retains initialized native bytecodes so material creation never compiles synchronously.
        std::vector<uint8_t> TextureLayerVertex, TextureLayerPixel;


        /// Stores the 1x1 opaque-white texture used by non-textured standard materials on the Windows 3D bridge.
        Microsoft::WRL::ComPtr<ID3D11Texture2D> WhiteTextureFallback;

        /// Stores the shader resource view used to sample the 3D opaque-white fallback texture.
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> WhiteTextureFallbackShaderResourceView;

        /// Stores the sampler state used by the directional shadow atlas texture.
        Microsoft::WRL::ComPtr<ID3D11SamplerState> ShadowSamplerState;

        /// Stores the diagnostic vertex shader that bypasses vertex buffers and emits a fullscreen triangle.
        Microsoft::WRL::ComPtr<ID3D11VertexShader> DiagnosticVertexShader;

        /// Stores the diagnostic pixel shader used to validate draw-call execution.
        Microsoft::WRL::ComPtr<ID3D11PixelShader> DiagnosticPixelShader;

        /// Stores the minimal diagnostic input layout used to validate native vertex-buffer submission.
        Microsoft::WRL::ComPtr<ID3D11InputLayout> DiagnosticInputLayout;

        /// Stores the input layout for position/normal/uv mesh vertices.
        Microsoft::WRL::ComPtr<ID3D11InputLayout> InputLayout;

        /// Stores the input layout for the directional shadow depth pass.
        Microsoft::WRL::ComPtr<ID3D11InputLayout> ShadowInputLayout;

        /// Stores the constant buffer used for world and view-projection transforms.
        Microsoft::WRL::ComPtr<ID3D11Buffer> TransformBuffer;

        /// Stores the constant buffer used by the directional shadow depth pass.
        Microsoft::WRL::ComPtr<ID3D11Buffer> ShadowTransformBuffer;

        /// Stores a tiny clip-space vertex buffer used for renderer diagnostics.
        Microsoft::WRL::ComPtr<ID3D11Buffer> DebugTriangleBuffer;

        /// <summary>Caches material none/front/back culling for ordinary and multisample visible scene draws.</summary>
        Win32MaterialRasterizerState MaterialRasterizers;

        /// <summary>Owns immutable material blending and depth states independently from UI and shadow passes.</summary>
        Win32MaterialOutputState MaterialOutputs;

        /// Stores the depth-stencil state for normal opaque 3D drawing.
        Microsoft::WRL::ComPtr<ID3D11DepthStencilState> DepthStencilState;

        /// Stores the rasterizer state used by the directional shadow depth pass.
        Microsoft::WRL::ComPtr<ID3D11RasterizerState> ShadowRasterizerState;

        /// <summary>Retains constant depth bias for hard ink while receiver-plane comparisons replace caster slope displacement.</summary>
        Microsoft::WRL::ComPtr<ID3D11RasterizerState> InkShadowRasterizerState;

        /// Stores the depth-stencil state used by the directional shadow depth pass.
        Microsoft::WRL::ComPtr<ID3D11DepthStencilState> ShadowDepthStencilState;

        /// Stores the vertex shader used by the directional shadow depth pass.
        Microsoft::WRL::ComPtr<ID3D11VertexShader> ShadowVertexShader;

        /// Stores the pixel shader used by the directional shadow depth pass.
        Microsoft::WRL::ComPtr<ID3D11PixelShader> ShadowPixelShader;

        /// Stores the typeless texture that backs the directional shadow depth atlas.
        Microsoft::WRL::ComPtr<ID3D11Texture2D> ShadowMapTexture;

        /// Stores the shader resource view used by forward shaders to sample the directional shadow atlas.
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ShadowMapShaderResourceView;

        /// Stores the depth-stencil view used while rendering the directional shadow atlas.
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> ShadowMapDepthStencilView;

        /// Caches the active camera view-projection matrix while visiting one render queue.
        ::float4x4 CurrentViewProjection;
        /// <summary>Owns isolated histories only for explicitly eligible room/Glass cameras.</summary>
        std::unordered_map<ICamera*,std::unique_ptr<Win32CameraTemporalPass>> CameraTemporalPasses;
        /// <summary>Assigns stable SDK viewport identifiers without truncating native camera pointers.</summary>
        std::unordered_map<ICamera*,uint32_t> CameraTemporalIds;
        /// <summary>Allocates monotonically increasing viewport identities during the renderer lifetime.</summary>
        uint32_t NextTemporalViewportId=1;
        /// <summary>Borrows explicitly registered native 3D subtree roots until their removal.</summary>
        std::unordered_set<Entity*> NativeResolutionEntities;
        /// <summary>Filters the current camera queue while preserving ordinary capture and shadow behavior.</summary>
        Win32CameraTemporalPass* ActiveTemporalPass=nullptr;
        /// <summary>Selects the dedicated real-motion pass instead of material color rendering.</summary>
        bool TemporalMotionPass=false;
        /// <summary>Selects native 3D geometry after successful reconstruction.</summary>
        bool NativeResolutionPass=false;
        /// <summary>Records actual successful SDK evaluation for honest settings status.</summary>
        bool DlssEvaluated=false;
        /// <summary>Records actual completed primary scene extents, excluding Glass and small auxiliary viewports.</summary>
        ::int4 SceneRenderResolution{};
        /// <summary>Recognizes text meshes and explicitly registered native 3D ancestor identities.</summary>
        bool IsNativeResolutionDrawable(IDrawable3D* drawable) const;
        /// <summary>Draws the current object's real deformation and material alpha into dedicated motion/depth.</summary>
        void DrawTemporalMotion(IDrawable3D* drawable,Win32RuntimeModel* model,const ::float4x4& worldViewProjection);

        /// Caches the active directional shadow view-projection matrix while the shadow pass visits the scene.
        ::float4x4 CurrentShadowViewProjection;

        /// Caches the active camera world-space position for the current 3D pass.
        ::float3 CurrentCameraPosition;

        /// Tracks whether the renderer is currently visiting drawables for the directional shadow pass.
        bool IsShadowPassActive = false;

        /// Caches uploaded shader resources by material id.
        std::unordered_map<std::string, std::unique_ptr<Win32ShaderResource>> MaterialShaderResources;

        /// Shares immutable authored constants by content while prepared materials own their GPU lifetime.
        DirectX11ConstantDataPool<Microsoft::WRL::ComPtr<ID3D11Buffer>> MaterialConstantBuffers;

        /// Retains the latest complete material bindings with inherited revision and exact mutable-layout validation.
        DirectX11MaterialBindingCache<ShaderRuntimeMaterial, DirectX11PreparedMaterial> PreparedMaterials;

        /// Tracks how many uploaded runtime models currently retain native vertex or index buffers.
        std::size_t LiveModelBufferCount = 0;

        /// Tracks the total native bytes currently retained by uploaded model vertex buffers.
        std::size_t LiveModelVertexBufferBytes = 0;

        /// Tracks the total native bytes currently retained by uploaded model index buffers.
        std::size_t LiveModelIndexBufferBytes = 0;

        /// Tracks the total native bytes currently retained by authored material constant buffers.
        std::size_t LiveMaterialConstantBufferBytes = 0;

    };

    /// Provides a native 2D renderer bridge that can draw packaged sprites, text, and UI shapes on Windows.
    class Win32RenderManager2D : public RenderManager2D, public IRenderVisitor2D {
    public:
        /// Selects a window's output surface and alpha contract on the same device before drawing that view.
        void SelectOutputWindow(DirectX11Bootstrap& output, Win32RenderAlphaMode alphaMode, Win32OverlayBackground background);

        /// Creates the native 2D bridge for one DirectX11 bootstrap.
        explicit Win32RenderManager2D(DirectX11Bootstrap& bootstrap);
        /// Reports readiness of the shared 2D shader pipeline without polling or blocking compilation.
        bool IsPipelineReady() const { return PipelinePrepared; }

        /// Applies the back-buffer alpha mode once at startup, before the first 2D pass. Straight keeps today's
        /// AlphaBlendState binds; Premultiplied binds PremultipliedDestinationBlendState at the same sites.
        /// <param name="alphaMode">How the back buffer's alpha channel is treated.</param>
        /// <exception cref="std::logic_error">Thrown when the alpha mode was already configured.</exception>
        void ConfigureAlphaMode(Win32RenderAlphaMode alphaMode);

        /// Binds the premultiplied-destination src-over blend state for the 3D pass of one camera in Premultiplied
        /// mode, creating the 2D pipeline state first when needed.
        /// <exception cref="std::logic_error">Thrown when the configured alpha mode is not Premultiplied.</exception>
        void BindPremultipliedDestinationBlendState();

        /// Restores native UI/forward encoding at b13 after scene passes use their own ink parameters.
        void BindOutputEncoding(bool premultipliedSource=false,bool linearSource=false);

        /// Returns the number of uploaded texture resources currently cached by the Windows bridge.
        std::size_t GetTextureResourceCount() const;

        /// Returns the number of engine-owned uploaded texture resources currently cached by the Windows bridge.
        std::size_t GetEngineOwnedTextureResourceCount() const;

        /// Builds a placeholder runtime texture from raw asset metadata.
        RuntimeTexture* BuildTextureFromRaw(TextureAsset* data) override;
        /// Uploads immutable authored pixels with a complete mip chain for perspective sampling.
        RuntimeTexture* BuildMipmappedTextureFromRaw(TextureAsset* data) override;
    private:
        /// Shares validation and resource ownership while preserving the requested mip policy.
        RuntimeTexture* UploadRawTexture(TextureAsset* data, bool mipmapped);
    public:


        /// Borrows the shared graphics device for native offscreen producers on the render thread.
#ifdef HELENGINE_LIGHTMAP
        /// <summary>Returns validated opaque linear diffuse pixels from an explicitly retained uploaded texture.</summary>
        hellm::Texture GetLightmapTexture(RuntimeTexture* texture) const;
#endif
        ID3D11Device* GetGraphicsDevice() const;

        /// Borrows the render-thread immediate context; producers must restore its pipeline state before returning.
        ID3D11DeviceContext* GetGraphicsContext() const;

        /// Registers a same-device RGBA8 shader resource without a CPU upload. ReleaseTexture releases the returned owner.
        RuntimeTexture* ImportGpuTexture(ID3D11Texture2D* texture, bool premultipliedAlpha = false);

        /// Creates color/depth attachments and registers their runtime texture owner.
        RenderTarget* CreateCameraTarget(int32_t width, int32_t height, bool mipmapped, bool linearHdr=false);
        /// Validates camera ownership and selects the target for subsequent 2D and 3D draws.
        Win32TextureResource* SelectCameraTarget(RenderTarget* target);
        /// Composes a premultiplied, full-output retained pass with exact one-to-one texel mapping.
        bool CompositeColorLayer(RenderTarget* target);
        /// Polls a bounded readback without stalling painting or presentation.
        ITextureReadbackOperation* ReadTextureRegionAsyncCore(RuntimeTexture* texture, int32_t x, int32_t y, int32_t width, int32_t height) override;

        /// Returns whether runtime font atlases support RGB coverage with grayscale fallback.
        bool get_SupportsRgbFontCoverage() override;

        /// Releases one runtime texture previously created by the Windows renderer.
        void ReleaseTexture(RuntimeTexture* texture) override;

        /// Releases one font asset previously materialized for the Windows renderer.
        void ReleaseFont(FontAsset* font) override;

        /// Flushes any deferred Windows runtime texture releases.
        void FlushReleasedTextures() override;

        /// Releases Windows renderer-owned 2D resources.
        void Dispose() override;

        /// Draws every queued 2D drawable for one camera.
        void RenderCamera(ICamera* camera);
        /// Draws shared debug commands on the full physical output after every authored camera.
        void RenderDebugBuildIndicator();

        /// Visits one queued 2D drawable and lets it dispatch into the concrete draw methods.
        void Visit(IDrawable2D* drawable) override;

        /// Draws one sprite directly into the active camera viewport.
        void DrawSprite(ISpriteDrawable2D* sprite) override;

        /// Draws one text string directly into the active camera viewport.
        void DrawText(ITextDrawable2D* text) override;

        /// Draws one UI shape directly into the active camera viewport.
        void DrawRoundedRect(IRoundedRectDrawable2D* shape) override;

        /// Uploads one validated RGBA8 rectangle into an existing Direct3D11 texture resource.
        void UpdateTextureRegionCore(
            ::RuntimeTexture* texture,
            int32_t x,
            int32_t y,
            int32_t width,
            int32_t height,
            Array<uint8_t>* rgba8,
            int32_t sourceRowPitch) override;

    private:
#if __has_include("ISystemTextBackend.hpp")
        /// Owns native DirectWrite system typography for the renderer and its retained command builder.
        std::unique_ptr<Win32SystemTextBackend> SystemText;
#endif
        /// Returns false while common backend shader loading is pending; creates 2D resources only once ready.
        bool EnsurePipelineState();
        /// Creates fixed composition state independently of any HLSL loading.
        void EnsureBlendStates();
        /// Retains a fixed-state creation failure without exposing partially initialized blends.
        std::exception_ptr BlendFailure;

        /// Owns generic background shader loading; never waits for workers during drawing or disposal.
        std::unique_ptr<DirectX11ShaderCompilation> ShaderCompilation;
        /// Retains pipeline initialization failures instead of retrying partially created GPU state.
        std::exception_ptr PipelineFailure;
        /// Becomes true only after every device object in this pipeline has been created.
        bool PipelinePrepared=false;


        /// Decodes retained commands for camera and final overlay passes without rebuilding their queues.
        void DrawCommands(RenderCommandList2D* commands, int& texturedQuadCount, int& glyphQuadCount, int& roundedRectCount, bool finalOverlay);

        /// Resolves one camera viewport against the current swap-chain size.
        D3D11_VIEWPORT ResolveViewport(ICamera* camera) const;

        /// Resolves an uploaded shader resource view for one runtime texture.
        ID3D11ShaderResourceView* ResolveTextureResourceView(RuntimeTexture* texture) const;

        /// Returns false before state mutation when quad/font shaders are pending; otherwise binds the draw state.
        bool PrepareTexturedQuadDraw(ID3D11ShaderResourceView* textureView, bool rgbFontCoverage = false, bool allowClearType = true, bool premultipliedSource = false, bool linearSource = false);

        /// Draws one textured quad in window-space pixel coordinates.
        void DrawTexturedQuad(
            ID3D11ShaderResourceView* textureView,
            float x,
            float y,
            float width,
            float height,
            float4 sourceRect,
            byte4 color,
            bool rgbFontCoverage = false,
            bool allowClearType = true);

        /// Projects resolved sprite corners while preserving their source-rectangle association.
        void DrawSpriteQuad(
            ID3D11ShaderResourceView* textureView,
            SpriteQuad2D quad,
            float4 sourceRect,
            byte4 color, bool premultipliedSource=false);

        /// Uploads quad vertices into the reusable dynamic buffer and issues one draw from the written range.
        void DrawQuadVertices(const void* vertices, UINT vertexCount);

        /// Draws one solid-color rectangle in window-space pixel coordinates.
        void DrawSolidRect(float x, float y, float width, float height, byte4 color);

        /// Configures the DirectX11 state used by one rounded-rect SDF draw.
        bool PrepareRoundedRectDraw();

        /// Draws one rounded rectangle using the native signed-distance-field shader path.
        void DrawRoundedRectSdf(float4 bounds, float radius, float borderThickness, byte4 fillColor, byte4 borderColor, int32_t corners);

        /// Applies the currently active scissor rectangle, or falls back to the full viewport when clipping is inactive.
        void ApplyScissorRect();

        /// Pushes one clip rectangle onto the active stack after converting it into the current viewport's scissor space.
        void PushClipRect(float4 clipRect);

        /// Pops the most recent clip rectangle and restores the previous scissor state.
        void PopClipRect();

        /// Resolves one raw clip rectangle into a viewport-clamped Direct3D scissor rectangle.
        D3D11_RECT ResolveScissorRect(float4 clipRect) const;

        /// Stores the DirectX11 bootstrap used for texture uploads.
        DirectX11Bootstrap& Bootstrap;

        /// Borrows the active camera target only during its render pass; null selects the presentation surface.
        Win32TextureResource* ActiveRenderTarget = nullptr;
        /// Borrows the presentation surface selected for the current view; its device is shared with Bootstrap.
        DirectX11Bootstrap* OutputBootstrap;

        /// Stores the dynamic quad vertex buffer reused by every 2D draw call.
        Microsoft::WRL::ComPtr<ID3D11Buffer> QuadVertexBuffer;

        /// Stores the number of vertices allocated in the reusable 2D quad buffer.
        UINT QuadVertexCapacity = 0;

        /// Stores the next vertex slot to write during the current 2D camera pass.
        UINT QuadVertexCursor = 0;

        /// Stores the input layout used by the 2D quad shader pipeline.
        Microsoft::WRL::ComPtr<ID3D11InputLayout> QuadInputLayout;

        /// Stores the fixed 2D quad vertex shader.
        Microsoft::WRL::ComPtr<ID3D11VertexShader> QuadVertexShader;

        /// Stores the fixed 2D quad pixel shader.
        Microsoft::WRL::ComPtr<ID3D11PixelShader> QuadPixelShader;

        /// Composites physical RGB glyph coverage against the opaque back buffer.
        Microsoft::WRL::ComPtr<ID3D11PixelShader> FontClearTypePixelShader;

        /// Uses atlas alpha when the back buffer requires transparent composition.
        Microsoft::WRL::ComPtr<ID3D11PixelShader> FontGrayscalePixelShader;

        /// Stores the fixed rounded-rect vertex shader.
        Microsoft::WRL::ComPtr<ID3D11VertexShader> RoundedRectVertexShader;

        /// Stores the fixed rounded-rect pixel shader.
        Microsoft::WRL::ComPtr<ID3D11PixelShader> RoundedRectPixelShader;

        /// Stores the default sampler used by sprite and text draws.
        Microsoft::WRL::ComPtr<ID3D11SamplerState> TextureSamplerState;

        /// Stores the alpha-blend state used by 2D UI draws.
        Microsoft::WRL::ComPtr<ID3D11BlendState> AlphaBlendState;

        /// Attenuates each background channel using the font shader's secondary output.
        Microsoft::WRL::ComPtr<ID3D11BlendState> FontClearTypeBlendState;

        /// Stores the Premultiplied-mode blend state shared by the 2D draws and each camera's 3D pass: straight-alpha
        /// source colors (SRC_ALPHA/INV_SRC_ALPHA) blended over a premultiplied destination whose alpha accumulates as
        /// ONE/INV_SRC_ALPHA.
        Microsoft::WRL::ComPtr<ID3D11BlendState> PremultipliedDestinationBlendState;

        /// Stores how the back buffer's alpha channel is treated; initialized through ConfigureAlphaMode and selected explicitly for each shared-device view.
        Win32RenderAlphaMode AlphaMode = Win32RenderAlphaMode::Straight;

        /// Tracks whether ConfigureAlphaMode already ran, so rendering and output selection cannot start before initialization.
        bool IsAlphaModeConfigured = false;

        /// Stores the rasterizer state used by 2D draws.
        Microsoft::WRL::ComPtr<ID3D11RasterizerState> RasterizerState;

        /// Enables multisample coverage when this renderer selects a 4x output on the shared device.
        Microsoft::WRL::ComPtr<ID3D11RasterizerState> MultisampleRasterizerState;

        /// Stores the disabled-depth state used by 2D overlay draws.
        Microsoft::WRL::ComPtr<ID3D11DepthStencilState> DepthStencilState;

        /// Stores the 1x1 white texture used for solid-color rectangle draws.
        Microsoft::WRL::ComPtr<ID3D11Texture2D> WhiteTexture;

        /// Stores the shader resource view for the 1x1 white texture.
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> WhiteShaderResourceView;

        /// Stores the rounded-rect constants consumed by the native SDF shader path.
        Microsoft::WRL::ComPtr<ID3D11Buffer> RoundedRectConstantBuffer;

        /// Stores per-view scRGB selection and Windows UI white for native 2D and ordinary forward shaders.
        Microsoft::WRL::ComPtr<ID3D11Buffer> OutputEncodingBuffer;

        /// Stores the currently active 2D camera viewport.
        D3D11_VIEWPORT CurrentViewport {};

        /// Tracks whether a 2D camera pass is currently active.
        bool HasActiveViewport = false;

        /// Stores the currently active nested scissor stack for the 2D command stream.
        std::vector<D3D11_RECT> ClipRectStack;

        /// Stores the currently effective scissor rectangle when clipping is active.
        D3D11_RECT CurrentScissorRect {};

        /// Tracks whether the current 2D pass has an active clipped scissor rectangle.
        bool HasActiveClipRect = false;

        /// Reuses one generated 2D command-list builder so the Windows bridge does not recreate a leaking builder graph every frame.
        std::unique_ptr<RenderCommandListBuilder2D> CommandListBuilder;
    };
#endif
}

