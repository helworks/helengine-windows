#include "directx9_shader_resource.hpp"
#include "directx9_cpu_transfer.hpp"
#include "ShaderMaterialAsset.hpp"
#include "ShaderAsset.hpp"
#include "ShaderProgramAsset.hpp"
#include "ShaderBinaryAsset.hpp"
#include "ShaderBindingAsset.hpp"
#include "ShaderBindingPolicies.hpp"
#include "ShaderBindingPolicy.hpp"
#include <cstring>
#include <memory>
#include <stdexcept>

namespace helengine::windows {
    DirectX9ShaderResource::DirectX9ShaderResource(IDirect3DDevice9* device,ShaderMaterialAsset* material,ShaderAsset* shader) {
        if(!device || !material || !shader || shader->TargetName!="dx9" || !shader->Programs || !shader->Binaries || material->VertexProgram.empty() || material->PixelProgram.empty() || material->Variant.empty())
            throw std::invalid_argument("DX9 material requires real packaged dx9 programs and an explicit variant.");
        StandardForward = shader->get_Id()=="ForwardStandardShader" && material->VertexProgram=="ForwardStandardShader.vs"
            && material->PixelProgram=="ForwardStandardShader.ps";
        for(ShaderStage stage:{ShaderStage::Vertex,ShaderStage::Pixel}) {
            const auto& name=stage==ShaderStage::Vertex?material->VertexProgram:material->PixelProgram;
            ShaderProgramAsset* program=nullptr;ShaderBinaryAsset* binary=nullptr;
            for(int i=0;i<shader->Programs->Length;++i) {
                auto* candidate=(*shader->Programs)[i];
                if(candidate && candidate->Name==name && candidate->Stage==stage) {
                    if(program)throw std::invalid_argument("Duplicate DX9 program metadata.");program=candidate;
                }
            }
            for(int i=0;i<shader->Binaries->Length;++i) {
                auto* candidate=(*shader->Binaries)[i];
                if(candidate && candidate->ProgramName==name && candidate->Stage==stage && candidate->TargetName=="dx9" && candidate->Variant==material->Variant) {
                    if(binary)throw std::invalid_argument("Duplicate DX9 program bytecode.");binary=candidate;
                }
            }
            if(!program || !binary || !binary->Bytecode || binary->Bytecode->Length<8 || binary->Bytecode->Length%4)
                throw std::invalid_argument("Missing or malformed DX9 material bytecode/metadata.");
            DWORD signature=0,end=0;std::memcpy(&signature,binary->Bytecode->Data,4);std::memcpy(&end,binary->Bytecode->Data+binary->Bytecode->Length-4,4);
            if(signature!=(stage==ShaderStage::Vertex?0xfffe0300u:0xffff0300u) || end!=0xffffu)
                throw std::invalid_argument("DX9 material payload must be the requested Shader Model 3 stage.");
            // Copy to aligned SDK words; the serialized asset is explicitly byte-addressed.
            std::vector<DWORD> words(binary->Bytecode->Length/4);std::memcpy(words.data(),binary->Bytecode->Data,binary->Bytecode->Length);
            if(stage==ShaderStage::Vertex)DirectX9Bootstrap::Check(device->CreateVertexShader(words.data(),Vertex.GetAddressOf()),"Create packaged DX9 vertex shader");
            else DirectX9Bootstrap::Check(device->CreatePixelShader(words.data(),Pixel.GetAddressOf()),"Create packaged DX9 pixel shader");
            CopyBindings(program);
        }
    }
    void DirectX9ShaderResource::CopyBindings(ShaderProgramAsset* program) {
        if(!program->Bindings)throw std::invalid_argument("DX9 compiled program is missing its binding table.");
        std::unique_ptr<ShaderBindingPolicy> policy(ShaderBindingPolicies::get_Default());
        for(int i=0;i<program->Bindings->Length;++i) {
            auto* source=(*program->Bindings)[i];
            if(!source || source->Set!=policy->get_DefaultSpace())throw std::invalid_argument("Unsupported DX9 descriptor set.");
            if(source->Type==ShaderResourceType::Sampler)continue; // Combined SM3 samplers share the Texture2D register.
            int slot=source->Slot-policy->GetSlot(source->Type,0);
            const bool shadowCube=source->Type==ShaderResourceType::TextureCube && StandardForward && program->Stage==ShaderStage::Pixel &&
                DirectX9CpuTransfer::StandardShadowCube(source->Name.raw(),slot);
            if(source->Type!=ShaderResourceType::ConstantBuffer && source->Type!=ShaderResourceType::Texture2D && !shadowCube)
                throw std::invalid_argument("Unsupported DX9 material binding: "+std::string(source->Name.raw()));
            if(slot<0)throw std::invalid_argument("DX9 binding slot is below its shared policy shift.");
            if(source->Type==ShaderResourceType::ConstantBuffer && (source->Size<=0 || source->Size%16 || slot+source->Size/16>(program->Stage==ShaderStage::Vertex?256:224)))
                throw std::invalid_argument("DX9 constant range exceeds the selected shader stage.");
            if(source->Type==ShaderResourceType::Texture2D && slot>=(program->Stage==ShaderStage::Vertex?4:16))
                throw std::invalid_argument("DX9 texture slot exceeds the selected shader stage.");
            Bindings.push_back({source->Name.raw(),program->Stage,source->Type,static_cast<UINT>(slot),static_cast<UINT>(source->Size)});
        }
    }
}
