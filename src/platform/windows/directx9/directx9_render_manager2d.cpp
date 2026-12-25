#include "directx9_render_manager2d.hpp"
#include "directx9_runtime_texture.hpp"
#include "directx9_cpu_transfer.hpp"
#include "TextureAsset.hpp"
#include "TextureAssetColorFormat.hpp"
#include "RenderCommand2DType.hpp"
#include <cmath>
#include <algorithm>
#include <memory>
#include <vector>
#include <stdexcept>

namespace helengine::windows {
    DirectX9RenderManager2D::DirectX9RenderManager2D(DirectX9Bootstrap& bootstrap):Bootstrap(bootstrap) {}
    RuntimeTexture* DirectX9RenderManager2D::BuildTextureFromRaw(TextureAsset* data) {
        if (!data || !data->Colors || data->Width <= 0 || data->Height <= 0 ||
            data->ColorFormat != TextureAssetColorFormat::Rgba32 || uint64_t(data->Width)*data->Height*4 != data->Colors->Length)
            throw std::invalid_argument("DX9 texture requires complete RGBA8 pixels and positive dimensions.");
        auto texture=std::make_unique<DirectX9RuntimeTexture>();
        texture->set_Id(data->get_Id());texture->set_Width(data->Width);texture->set_Height(data->Height);texture->set_IsEngineOwned(data->IsEngineOwned);
        DirectX9Bootstrap::Check(Bootstrap.GetDevice()->CreateTexture(data->Width,data->Height,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,texture->Resource.GetAddressOf(),nullptr),"CreateTexture");
        UpdateTextureRegionCore(texture.get(),0,0,data->Width,data->Height,data->Colors,data->Width*4);
        return texture.release();
    }
    void DirectX9RenderManager2D::UpdateTextureRegionCore(RuntimeTexture* texture,int32_t x,int32_t y,int32_t width,int32_t height,Array<uint8_t>* pixels,int32_t stride) {
        if (!texture || !pixels || x<0 || y<0 || width<=0 || height<=0 || x>texture->get_Width()-width || y>texture->get_Height()-height ||
            int64_t(stride)<int64_t(width)*4 || int64_t(stride)*(height-1)+int64_t(width)*4>pixels->Length)
            throw std::invalid_argument("Invalid DX9 RGBA8 texture update region.");
        auto* native=static_cast<DirectX9RuntimeTexture*>(texture);
        RECT region{x,y,x+width,y+height};D3DLOCKED_RECT mapped{};
        DirectX9Bootstrap::Check(native->Resource->LockRect(0,&mapped,&region,0),"Texture::LockRect");
        DirectX9CpuTransfer::RgbaToBgra(static_cast<uint8_t*>(mapped.pBits),mapped.Pitch,pixels->Data,stride,width,height);
        DirectX9Bootstrap::Check(native->Resource->UnlockRect(0),"Texture::UnlockRect");
    }
    void DirectX9RenderManager2D::Overlay(IRenderQueue2D* queue) {
        if (!queue || !queue->get_Count()) return;
        Builder.set_SystemTextBackend(get_SystemTextBackend());
        DrawCommands(Builder.Build(queue));
    }
    void DirectX9RenderManager2D::DrawCommands(RenderCommandList2D* list) {
        if (!list || !list->get_Count()) return;
        auto* device=Bootstrap.GetDevice();
        DirectX9Bootstrap::Check(device->SetVertexShader(nullptr),"2D SetVertexShader");
        DirectX9Bootstrap::Check(device->SetPixelShader(nullptr),"2D SetPixelShader");
        DirectX9Bootstrap::Check(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1),"2D SetFVF");
        device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);device->SetRenderState(D3DRS_LIGHTING,FALSE);
        device->SetRenderState(D3DRS_ZENABLE,FALSE);device->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
        device->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);device->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
        device->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);device->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
        device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE);device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);device->SetTextureStageState(0,D3DTSS_COLORARG2,D3DTA_DIFFUSE);
        device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_MODULATE);device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);device->SetTextureStageState(0,D3DTSS_ALPHAARG2,D3DTA_DIFFUSE);
        device->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);
        device->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);device->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
        device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);device->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE,FALSE);
        std::vector<RECT> clips;
        D3DVIEWPORT9 viewport{};DirectX9Bootstrap::Check(device->GetViewport(&viewport),"2D GetViewport");
        const RECT full{static_cast<LONG>(viewport.X),static_cast<LONG>(viewport.Y),static_cast<LONG>(viewport.X+viewport.Width),static_cast<LONG>(viewport.Y+viewport.Height)};
        for(int i=0;i<list->get_Count();++i) {
            const auto type=list->GetCommandType(i);
            if(type==RenderCommand2DType::ClipPush) {
                const auto bounds=list->GetClipPushRect(list->GetClipPushPayloadIndex(i));
                RECT child{static_cast<LONG>(std::floor(bounds.X.ToSingle())),static_cast<LONG>(std::floor(bounds.Y.ToSingle())),static_cast<LONG>(std::ceil(static_cast<float>(bounds.X+bounds.Z))),static_cast<LONG>(std::ceil(static_cast<float>(bounds.Y+bounds.W)))};
                RECT clipped{};DirectX9CpuTransfer::IntersectClip(&clipped.left,clips.empty()?&full.left:&clips.back().left,&child.left);clips.push_back(clipped);
                DirectX9Bootstrap::Check(device->SetScissorRect(&clipped),"2D SetScissorRect push");device->SetRenderState(D3DRS_SCISSORTESTENABLE,TRUE);
            }
            else if(type==RenderCommand2DType::ClipPop) {
                if(clips.empty())throw std::invalid_argument("DX9 UI clip stack underflow.");clips.pop_back();
                if(clips.empty())device->SetRenderState(D3DRS_SCISSORTESTENABLE,FALSE);
                else DirectX9Bootstrap::Check(device->SetScissorRect(&clips.back()),"2D SetScissorRect pop");
            }
            else if(type==RenderCommand2DType::TexturedQuad) {int p=list->GetTexturedQuadPayloadIndex(i);Quad(list->GetTexturedQuadTexture(p),list->GetTexturedQuadBounds(p),list->GetTexturedQuadSourceRect(p),list->GetTexturedQuadColor(p),list->GetTexturedQuadRotation(p));}
            else if(type==RenderCommand2DType::GlyphQuad) {int p=list->GetGlyphQuadPayloadIndex(i);Quad(list->GetGlyphQuadTexture(p),list->GetGlyphQuadBounds(p),list->GetGlyphQuadSourceRect(p),list->GetGlyphQuadColor(p),0);}
            else if(type==RenderCommand2DType::RoundedRect) {
                int p=list->GetRoundedRectPayloadIndex(i);auto b=list->GetRoundedRectBounds(p);auto c=list->GetRoundedRectFillColor(p);
                if(list->GetRoundedRectBorderThickness(p)!=0) throw std::runtime_error("DX9 rounded panel borders are not implemented.");
                const float radius=std::min(static_cast<float>(list->GetRoundedRectRadius(p)),std::min(b.Z.ToSingle(),b.W.ToSingle())*.5f);
                for(int row=0;row<static_cast<int>(std::ceil(b.W.ToSingle()));++row) {
                    float dy=std::max(radius-(row+.5f),row+.5f-(b.W.ToSingle()-radius));
                    float margin=dy>0?radius-std::sqrt(std::max(0.f,radius*radius-dy*dy)):0;
                    Quad(get_PixelTexture(),float4(b.X+margin,b.Y+row,b.Z-margin*2,1),float4(0,0,1,1),c,0);
                }
            } else throw std::runtime_error("Unsupported DX9 Core 2D command.");
        }
        if(!clips.empty())throw std::invalid_argument("DX9 UI clip stack is unbalanced.");
        device->SetRenderState(D3DRS_SCISSORTESTENABLE,FALSE);
    }
    void DirectX9RenderManager2D::Quad(RuntimeTexture* texture,float4 b,float4 uv,byte4 color,RealEvaluation rotation) {
        struct Vertex {float X,Y,Z,W;DWORD Color;float U,V;};
        Vertex corners[4];const float angle=static_cast<float>(rotation),co=std::cos(angle),si=std::sin(angle);
        for(int i=0;i<4;++i) {
            const float x=(i&1)*b.Z.ToSingle(),y=(i>>1)*b.W.ToSingle();
            const float dx=x-b.Z.ToSingle()*.5f,dy=y-b.W.ToSingle()*.5f;
            corners[i]={b.X.ToSingle()+b.Z.ToSingle()*.5f+co*dx-si*dy-.5f,b.Y.ToSingle()+b.W.ToSingle()*.5f+si*dx+co*dy-.5f,0,1,D3DCOLOR_ARGB(color.W,color.X,color.Y,color.Z),uv.X.ToSingle()+(i&1)*uv.Z.ToSingle(),uv.Y.ToSingle()+(i>>1)*uv.W.ToSingle()};
        }
        Vertex triangles[]{corners[0],corners[1],corners[2],corners[2],corners[1],corners[3]};
        auto* native=static_cast<DirectX9RuntimeTexture*>(texture?texture:get_PixelTexture());
        DirectX9Bootstrap::Check(Bootstrap.GetDevice()->SetTexture(0,native->Resource.Get()),"2D SetTexture");
        DirectX9Bootstrap::Check(Bootstrap.GetDevice()->DrawPrimitiveUP(D3DPT_TRIANGLELIST,2,triangles,sizeof(Vertex)),"2D DrawPrimitiveUP");
    }
    void DirectX9RenderManager2D::DrawSprite(ISpriteDrawable2D*) {throw std::logic_error("DX9 sprites require the Core ordered camera queue.");}
    void DirectX9RenderManager2D::DrawText(ITextDrawable2D*) {throw std::logic_error("DX9 text requires the Core ordered camera queue.");}
    void DirectX9RenderManager2D::DrawRoundedRect(IRoundedRectDrawable2D*) {throw std::logic_error("DX9 panels require the Core ordered camera queue.");}
}
