#pragma once
#include "directx9_bootstrap.hpp"
#include "RenderManager3D.hpp"
#include "IRenderVisitor3D.hpp"
#include "IShaderRenderManager3D.hpp"
#include "ShaderCompileTarget.hpp"
#include "float4x4.hpp"
#include "directx9_shader_resource.hpp"
#include <memory>
#include <unordered_map>
#include <array>
class ShaderRuntimeMaterial;

namespace helengine::windows {
    class DirectX9RenderManager2D;
    /// Renders the owning generated Core's live cameras and queues using native Direct3D 9.
    class DirectX9RenderManager3D : public RenderManager3D, public IRenderVisitor3D, public IShaderRenderManager3D {
    public:
        /// Borrows the host device and the same Core's 2D manager.
        DirectX9RenderManager3D(DirectX9Bootstrap& bootstrap,DirectX9RenderManager2D& overlay);
        /// Builds an indexed resource preserving all authored geometry.
        RuntimeModel* BuildModelFromRaw(ModelAsset* data) override;
        /// Uses the shared Core shader material loader and authored layout bindings.
        RuntimeMaterial* BuildMaterialFromRawAsset(ContentManager* content,HeCppString path) override;
        /// Copies standard material layout, state, texture defaults and authored constant buffers.
        RuntimeMaterial* BuildMaterialFromRaw(ShaderMaterialAsset* material,ShaderAsset* shader) override;
        /// Releases packaged device programs when their owning root material is released.
        void ReleaseMaterial(RuntimeMaterial* material) override;
        /// Advertises the actual native Shader Model 3 target.
        ShaderCompileTarget get_ShaderCompileTarget() override { return ShaderCompileTarget::DirectX9; }
        /// Rejects live replacement until all owning packaged program pairs can be replaced atomically.
        void InvalidateShaderResources(HeCppString id,ShaderAsset* shader) override;
        /// Traverses enabled cameras in priority order; host owns Begin/End/Present.
        void Draw() override;
        /// Draws every ordered submesh with its bound material.
        void Visit(IDrawable3D* drawable) override;
        /// Releases native shader ownership and inherited resources.
        void Dispose() override;
        /// Returns the actual number of indexed draws in the last frame.
        int32_t get_LastDrawCallCount() override { return DrawCalls; }
    private:
        /// Binds one camera's authored viewport, clears and Core math transforms.
        void PrepareCamera(ICamera* camera);
        /// Uploads a Core matrix with explicit Real to IEEE32 conversions.
        void UploadMatrix(UINT slot,const float4x4& matrix);
        /// Binds actual SM3 resources, preparing shared transforms once per Visit while retaining per-material flags.
        void BindPackagedMaterial(ShaderRuntimeMaterial* material,const float4x4& world,const float4x4& normal,std::array<float,56>& transforms,bool& transformsPrepared);
        /// Converts one Core matrix to the shared column-major material byte contract.
        static void StoreColumnMajor(float* destination,const float4x4& matrix);
        /// Borrows host graphics lifetime.
        DirectX9Bootstrap& Bootstrap;
        /// Borrows the same scene's ordered HUD renderer.
        DirectX9RenderManager2D& Overlay;
        /// Owns the Shader Model 3 transform and lighting program.
        Microsoft::WRL::ComPtr<IDirect3DVertexShader9> VertexShader;
        /// Owns the Shader Model 3 textured color and opacity program.
        Microsoft::WRL::ComPtr<IDirect3DPixelShader9> PixelShader;
        /// Identifies the active camera for layer filtering.
        ICamera* Camera = nullptr;
        /// Counts actual submesh submissions rather than simulation steps.
        int32_t DrawCalls = 0;
        /// Retains the current Core camera transform for per-object packaged TransformBuffer data.
        float4x4 ViewProjection;
        /// Retains fallback directional light registers when an authored program uses overlapping c-register ranges.
        std::array<float,32> CameraLights{};
        /// Owns packaged program pairs per root material; instances resolve that root through Core.
        std::unordered_map<RuntimeMaterial*,std::unique_ptr<DirectX9ShaderResource>> MaterialPrograms;
    };
}
