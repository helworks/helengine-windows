#include "directx9_render_manager3d.hpp"
#include "directx9_render_manager2d.hpp"
#include "directx9_runtime_model.hpp"
#include "directx9_runtime_texture.hpp"
#include "directx9_shader_source.hpp"
#include "directx9_cpu_transfer.hpp"
#include "Core.hpp"
#include "ObjectManager.hpp"
#include "Entity.hpp"
#include "ICamera.hpp"
#include "IRenderQueue3D.hpp"
#include "IDrawable3D.hpp"
#include "RuntimeSubmesh.hpp"
#include "RuntimeMaterial.hpp"
#include "MaterialRenderState.hpp"
#include "MaterialBlendMode.hpp"
#include "MaterialCullMode.hpp"
#include "MaterialTextureSampling.hpp"
#include "RuntimeMaterialLightingModel.hpp"
#include "CameraClearSettings.hpp"
#include "DirectionalLightComponent.hpp"
#include "LightDirectionUtility.hpp"
#include "ShaderRuntimeMaterial.hpp"
#include "MaterialPropertyBlock.hpp"
#include "MaterialLayout.hpp"
#include "MaterialLayoutBindings.hpp"
#include "MaterialLayoutBinding.hpp"
#include "MaterialLayoutBuilder.hpp"
#include "ShaderRuntimeMaterialLoader.hpp"
#include "ShaderMaterialAsset.hpp"
#include "ShaderAsset.hpp"
#include "StandardMaterialTextureBindingDefaults.hpp"
#include <d3dcompiler.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>
#include <memory>
#include <array>

namespace helengine::windows {
    DirectX9RenderManager3D::DirectX9RenderManager3D(DirectX9Bootstrap& bootstrap,DirectX9RenderManager2D& overlay):Bootstrap(bootstrap),Overlay(overlay) {
        Microsoft::WRL::ComPtr<ID3DBlob> vertex,pixel,errors;
        HRESULT result=D3DCompile(DirectX9ShaderSource,std::strlen(DirectX9ShaderSource),"HelengineDX9",nullptr,nullptr,"VS","vs_3_0",D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY,0,vertex.GetAddressOf(),errors.GetAddressOf());
        if(FAILED(result)) throw std::runtime_error(errors?static_cast<const char*>(errors->GetBufferPointer()):"DX9 vertex shader compilation failed.");
        errors.Reset();result=D3DCompile(DirectX9ShaderSource,std::strlen(DirectX9ShaderSource),"HelengineDX9",nullptr,nullptr,"PS","ps_3_0",D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY,0,pixel.GetAddressOf(),errors.GetAddressOf());
        if(FAILED(result)) throw std::runtime_error(errors?static_cast<const char*>(errors->GetBufferPointer()):"DX9 pixel shader compilation failed.");
        DirectX9Bootstrap::Check(Bootstrap.GetDevice()->CreateVertexShader(static_cast<const DWORD*>(vertex->GetBufferPointer()),VertexShader.GetAddressOf()),"CreateVertexShader");
        DirectX9Bootstrap::Check(Bootstrap.GetDevice()->CreatePixelShader(static_cast<const DWORD*>(pixel->GetBufferPointer()),PixelShader.GetAddressOf()),"CreatePixelShader");
    }
    RuntimeModel* DirectX9RenderManager3D::BuildModelFromRaw(ModelAsset* data) {return new DirectX9RuntimeModel(Bootstrap.GetDevice(),data);}
    RuntimeMaterial* DirectX9RenderManager3D::BuildMaterialFromRawAsset(ContentManager* content,HeCppString path) {
        return ShaderRuntimeMaterialLoader::BuildMaterialFromRawAsset(this,content,path);
    }
    RuntimeMaterial* DirectX9RenderManager3D::BuildMaterialFromRaw(ShaderMaterialAsset* material,ShaderAsset* shader) {
        if(!material || !shader || material->ShaderAssetId != shader->get_Id()) throw std::invalid_argument("DX9 material requires matching shader assets.");
        auto programs=std::make_unique<DirectX9ShaderResource>(Bootstrap.GetDevice(),material,shader);
        auto result=std::make_unique<ShaderRuntimeMaterial>();
        try {
        result->set_Id(material->get_Id());
        result->SetLayout(MaterialLayoutBuilder::Build(material,shader));
        result->SetRenderState(material->RenderState);
        result->ApplyConstantBufferDefaults(material->ConstantBuffers);
        result->set_LightingModel(RuntimeMaterialLightingModel::Unlit);
        result->set_CastsShadows(material->CastsShadows);result->set_ReceivesShadows(material->ReceivesShadows);
        StandardMaterialTextureBindingDefaults::Apply(result.get(),&Overlay);
        MaterialPrograms.emplace(result.get(),std::move(programs));
        return result.release();
        } catch(...) {result->Dispose();throw;}
    }
    void DirectX9RenderManager3D::ReleaseMaterial(RuntimeMaterial* material) {MaterialPrograms.erase(material);RenderManager3D::ReleaseMaterial(material);}
    void DirectX9RenderManager3D::InvalidateShaderResources(HeCppString,ShaderAsset*) {throw std::runtime_error("DX9 standard material shader replacement is not implemented.");}
    void DirectX9RenderManager3D::UploadMatrix(UINT slot,const float4x4& m) {
        const float value[]{m.M11.ToSingle(),m.M12.ToSingle(),m.M13.ToSingle(),m.M14.ToSingle(),m.M21.ToSingle(),m.M22.ToSingle(),m.M23.ToSingle(),m.M24.ToSingle(),m.M31.ToSingle(),m.M32.ToSingle(),m.M33.ToSingle(),m.M34.ToSingle(),m.M41.ToSingle(),m.M42.ToSingle(),m.M43.ToSingle(),m.M44.ToSingle()};
        DirectX9Bootstrap::Check(Bootstrap.GetDevice()->SetVertexShaderConstantF(slot,value,4),"SetVertexShaderConstantF matrix");
    }
    void DirectX9RenderManager3D::Draw() {
        DrawCalls=0;
        auto* owner=get_OwnerCore();
        if(!owner || !owner->get_ObjectManager()) throw std::logic_error("DX9 Draw requires an owning Core object manager.");
        auto* list=owner->get_ObjectManager()->get_Cameras();
        std::vector<ICamera*> cameras;
        for(int i=0;i<list->Count();++i) cameras.push_back((*list)[i]);
        std::stable_sort(cameras.begin(),cameras.end(),[](ICamera* a,ICamera* b){return a->get_CameraDrawOrder()<b->get_CameraDrawOrder();});
        for(auto* camera:cameras) {
            if(!camera || !camera->get_Parent() || !camera->get_Parent()->get_IsHierarchyEnabled()) continue;
            Camera=camera;PrepareCamera(camera);
            camera->get_RenderQueue3D()->VisitOrdered(this);
            Overlay.Overlay(camera->get_RenderQueue2D());
        }
        Camera=nullptr;
    }
    void DirectX9RenderManager3D::PrepareCamera(ICamera* camera) {
        if(camera->get_RenderTarget()) throw std::runtime_error("DX9 camera render targets are not implemented.");
        auto* device=Bootstrap.GetDevice();const auto v=camera->get_Viewport();
        D3DVIEWPORT9 viewport{static_cast<DWORD>(v.X.ToSingle()*Bootstrap.GetWidth()),static_cast<DWORD>(v.Y.ToSingle()*Bootstrap.GetHeight()),static_cast<DWORD>(v.Z.ToSingle()*Bootstrap.GetWidth()),static_cast<DWORD>(v.W.ToSingle()*Bootstrap.GetHeight()),0,1};
        DirectX9Bootstrap::Check(device->SetViewport(&viewport),"SetViewport");
        auto clear=camera->get_ClearSettings();const auto c=clear.get_ClearColor();
        DWORD flags=(clear.get_ClearColorEnabled()?D3DCLEAR_TARGET:0)|(clear.get_ClearDepthEnabled()?D3DCLEAR_ZBUFFER:0)|(clear.get_ClearStencilEnabled()?D3DCLEAR_STENCIL:0);
        if(flags) DirectX9Bootstrap::Check(device->Clear(0,nullptr,flags,DirectX9CpuTransfer::CameraClear(c.X.ToSingle(),c.Y.ToSingle(),c.Z.ToSingle(),c.W.ToSingle()),clear.get_ClearDepth(),clear.get_ClearStencil()),"Clear");
        DirectX9Bootstrap::Check(device->SetVertexShader(VertexShader.Get()),"SetVertexShader");DirectX9Bootstrap::Check(device->SetPixelShader(PixelShader.Get()),"SetPixelShader");
        DirectX9Bootstrap::Check(device->SetFVF(D3DFVF_XYZ|D3DFVF_NORMAL|D3DFVF_TEX1),"SetFVF");
        auto eye=camera->get_Parent()->get_Position();auto orientation=camera->get_Parent()->get_Orientation();
        auto target=eye+float4::RotateVector(float3(0,0,-1),orientation);auto up=float4::RotateVector(float3(0,1,0),orientation);
        float4x4 view,projection,vp;
        float4x4::CreateLookAt__ref0_ref1_ref2_out3(eye,target,up,view);
        float4x4::CreatePerspectiveFieldOfView__out4(camera->get_FieldOfView(),Real(viewport.Width)/Real(viewport.Height),camera->get_NearPlaneDistance(),camera->get_FarPlaneDistance(),projection);
        float4x4::Multiply__ref0_ref1_out2(view,projection,vp);ViewProjection=vp;UploadMatrix(8,vp);
        float lights[32]{};int count=0;
        auto* directional=get_OwnerCore()->get_ObjectManager()->get_DirectionalLights();
        for(int i=0;i<directional->Count() && count<4;++i) {
            auto* light=(*directional)[i];if(!light->get_Parent()->get_IsHierarchyEnabled() || !(light->get_Parent()->get_LayerMask()&camera->get_LayerMask()))continue;
            const auto direction=LightDirectionUtility::GetLightDirection(light);const auto color=light->get_Color();const float intensity=static_cast<float>(light->get_Intensity());
            lights[count*4]=-direction.X.ToSingle();lights[count*4+1]=-direction.Y.ToSingle();lights[count*4+2]=-direction.Z.ToSingle();
            lights[16+count*4]=color.X.ToSingle()*intensity;lights[17+count*4]=color.Y.ToSingle()*intensity;lights[18+count*4]=color.Z.ToSingle()*intensity;++count;
        }
        DirectX9Bootstrap::Check(device->SetVertexShaderConstantF(12,lights,8),"SetVertexShaderConstantF lights");
        std::copy(std::begin(lights),std::end(lights),CameraLights.begin());
        device->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);device->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
        device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);device->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
    }
    void DirectX9RenderManager3D::Visit(IDrawable3D* drawable) {
        if(!drawable || !drawable->get_Parent() || !drawable->get_Parent()->get_IsHierarchyEnabled() || !(drawable->get_Parent()->get_LayerMask()&Camera->get_LayerMask()))return;
        auto* model=static_cast<DirectX9RuntimeModel*>(drawable->get_Model());
        if(!model) throw std::invalid_argument("DX9 drawable requires a runtime model.");
        auto world=drawable->get_Parent()->get_WorldTransformMatrix();float4x4 normal;
        float4x4::TryInverseTranspose__ref0_out1(world,normal);UploadMatrix(0,world);UploadMatrix(4,normal);
        auto* device=Bootstrap.GetDevice();
        DirectX9Bootstrap::Check(device->SetStreamSource(0,model->Vertices.Get(),0,sizeof(DirectX9RuntimeModel::Vertex)),"SetStreamSource");DirectX9Bootstrap::Check(device->SetIndices(model->Indices.Get()),"SetIndices");
        auto* parts=model->get_Submeshes();auto* materials=drawable->get_Materials();
        // Reuse only within this drawable/camera visit; flags remain material-dependent.
        std::array<float,56> packagedTransforms{};bool packagedTransformsPrepared=false;
        for(int i=0;i<parts->Length;++i) {
            auto* part=(*parts)[i];if(!part->IndexCount) continue;
            if(!materials || i>=materials->Length || !(*materials)[i])throw std::invalid_argument("DX9 submesh material binding is missing.");
            auto* material=(*materials)[i];auto* state=material->get_RenderState();
            const auto cull=state->get_CullMode();device->SetRenderState(D3DRS_CULLMODE,cull==MaterialCullMode::None?D3DCULL_NONE:cull==MaterialCullMode::Back?D3DCULL_CW:D3DCULL_CCW);
            device->SetRenderState(D3DRS_ZENABLE,state->get_DepthTestEnabled());device->SetRenderState(D3DRS_ZWRITEENABLE,state->get_DepthWriteEnabled());
            device->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);device->SetRenderState(D3DRS_ALPHABLENDENABLE,state->get_BlendMode()==MaterialBlendMode::AlphaBlend);
            if(auto* shaderMaterial=dynamic_cast<ShaderRuntimeMaterial*>(material)) {
                BindPackagedMaterial(shaderMaterial,world,normal,packagedTransforms,packagedTransformsPrepared);
            } else {
                DirectX9Bootstrap::Check(device->SetVertexShader(VertexShader.Get()),"Bind generic DX9 vertex shader");
                DirectX9Bootstrap::Check(device->SetPixelShader(PixelShader.Get()),"Bind generic DX9 pixel shader");
                UploadMatrix(0,world);UploadMatrix(4,normal);UploadMatrix(8,ViewProjection);
                DirectX9Bootstrap::Check(device->SetVertexShaderConstantF(12,CameraLights.data(),8),"Restore generic directional lights");
                float unlit[]{material->get_LightingModel()==RuntimeMaterialLightingModel::Unlit?1.f:0.f,0,0,0};device->SetVertexShaderConstantF(20,unlit,1);
                float tint[]{1,1,1,1};float alpha[]{0,128.f/255.f,0,0};
                device->SetPixelShaderConstantF(0,tint,1);device->SetPixelShaderConstantF(1,alpha,1);
                auto* texture=material->ResolvePrimaryTexture();auto* native=static_cast<DirectX9RuntimeTexture*>(texture?texture:Overlay.get_PixelTexture());
                device->SetTexture(0,native->Resource.Get());
            }
            const DWORD address=material->get_TextureSampling()==MaterialTextureSampling::ClampAnisotropic16?D3DTADDRESS_CLAMP:D3DTADDRESS_WRAP;
            device->SetSamplerState(0,D3DSAMP_ADDRESSU,address);device->SetSamplerState(0,D3DSAMP_ADDRESSV,address);
            DirectX9Bootstrap::Check(device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,model->VertexCount,part->IndexStart,part->IndexCount/3),"DrawIndexedPrimitive");++DrawCalls;
        }
    }
    void DirectX9RenderManager3D::StoreColumnMajor(float* destination,const float4x4& m) {
        const float rowMajor[]{m.M11.ToSingle(),m.M12.ToSingle(),m.M13.ToSingle(),m.M14.ToSingle(),m.M21.ToSingle(),m.M22.ToSingle(),m.M23.ToSingle(),m.M24.ToSingle(),m.M31.ToSingle(),m.M32.ToSingle(),m.M33.ToSingle(),m.M34.ToSingle(),m.M41.ToSingle(),m.M42.ToSingle(),m.M43.ToSingle(),m.M44.ToSingle()};
        DirectX9CpuTransfer::ColumnMajorMatrix(destination,rowMajor);
    }
    void DirectX9RenderManager3D::BindPackagedMaterial(ShaderRuntimeMaterial* material,const float4x4& world,const float4x4& normal,std::array<float,56>& transforms,bool& transformsPrepared) {
        auto found=MaterialPrograms.find(material->ResolveRootMaterial());
        if(found==MaterialPrograms.end())throw std::invalid_argument("DX9 shader material has no loaded packaged program pair.");
        auto& program=*found->second;auto* device=Bootstrap.GetDevice();
        DirectX9Bootstrap::Check(device->SetVertexShader(program.Vertex.Get()),"Bind packaged vertex shader");
        DirectX9Bootstrap::Check(device->SetPixelShader(program.Pixel.Get()),"Bind packaged pixel shader");
        if(!transformsPrepared) {
            float4x4 wvp;auto copy=world;
            float4x4::Multiply__ref0_ref1_out2(copy,ViewProjection,wvp);
            StoreColumnMajor(transforms.data(),world);StoreColumnMajor(transforms.data()+16,wvp);StoreColumnMajor(transforms.data()+32,normal);
            const auto eye=Camera->get_Parent()->get_Position();transforms[48]=eye.X.ToSingle();transforms[49]=eye.Y.ToSingle();transforms[50]=eye.Z.ToSingle();transforms[51]=1;
            transformsPrepared=true;
        }
        const bool unlit=material->get_LightingModel()==RuntimeMaterialLightingModel::Unlit;
        DirectX9CpuTransfer::MaterialFlags(transforms.data()+52,unlit);
        for(const auto& binding:program.Bindings) {
            // ForwardStandardShader returns DiffuseTexture * BaseColorBuffer before accessing any lighting resources.
            if(program.StandardForward && unlit && binding.Stage==ShaderStage::Pixel &&
                (binding.Type==ShaderResourceType::TextureCube || binding.Name=="ForwardLightBuffer" ||
                 binding.Name=="ShadowBuffer" || binding.Name=="shadowAtlasTexture")) continue;
            if(binding.Type==ShaderResourceType::TextureCube)
                throw std::invalid_argument("DX9 shadow cubes require the unlit forward path.");
            if(binding.Type==ShaderResourceType::ConstantBuffer) {
                std::vector<float> constants;const float* data=nullptr;
                if(binding.Name=="TransformBuffer" && binding.Slot==0) {
                    if(binding.Size!=sizeof(transforms))throw std::invalid_argument("DX9 TransformBuffer must preserve the Core 224-byte matrix/camera/flags contract.");
                    data=transforms.data();
                } else {
                    Array<uint8_t>* bytes=nullptr;const bool resolved=material->TryResolveConstantBufferData__out1(binding.Name,bytes);
                    const std::unique_ptr<Array<uint8_t>> owned(bytes);
                    if(!resolved || !bytes || bytes->Length!=binding.Size)throw std::invalid_argument("DX9 material constants do not match their reflected logical layout: "+binding.Name);
                    constants.resize(binding.Size/sizeof(float));std::memcpy(constants.data(),bytes->Data,binding.Size);data=constants.data();
                }
                DirectX9Bootstrap::Check(binding.Stage==ShaderStage::Vertex?device->SetVertexShaderConstantF(binding.Slot,data,binding.Size/16):device->SetPixelShaderConstantF(binding.Slot,data,binding.Size/16),"Upload packaged material constant range");
            } else {
                RuntimeTexture* texture=nullptr;RuntimeMaterial* current=material;
                while(current && !texture) {
                    auto* owner=dynamic_cast<ShaderRuntimeMaterial*>(current);
                    if(!owner)break;int index=owner->get_Layout()->FindTextureBindingIndex(binding.Name);
                    if(index>=0)texture=owner->get_Properties()->GetTexture(index);
                    current=owner->get_ParentMaterial();
                }
                auto* native=static_cast<DirectX9RuntimeTexture*>(texture?texture:Overlay.get_PixelTexture());
                const DWORD slot=binding.Stage==ShaderStage::Vertex?D3DVERTEXTEXTURESAMPLER0+binding.Slot:binding.Slot;
                DirectX9Bootstrap::Check(device->SetTexture(slot,native->Resource.Get()),"Bind packaged combined texture sampler");
                const DWORD address=material->get_TextureSampling()==MaterialTextureSampling::ClampAnisotropic16?D3DTADDRESS_CLAMP:D3DTADDRESS_WRAP;
                DirectX9Bootstrap::Check(device->SetSamplerState(slot,D3DSAMP_ADDRESSU,address),"Bind texture U address");DirectX9Bootstrap::Check(device->SetSamplerState(slot,D3DSAMP_ADDRESSV,address),"Bind texture V address");
                DirectX9Bootstrap::Check(device->SetSamplerState(slot,D3DSAMP_MINFILTER,D3DTEXF_LINEAR),"Bind texture min filter");DirectX9Bootstrap::Check(device->SetSamplerState(slot,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR),"Bind texture mag filter");
            }
        }
    }
    void DirectX9RenderManager3D::Dispose() {MaterialPrograms.clear();VertexShader.Reset();PixelShader.Reset();RenderManager3D::Dispose();}
}
