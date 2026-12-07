#include "platform/windows/painting/win32_paint_surface_factory.hpp"
#include "platform/windows/painting/win32_paint_surface.hpp"
#include "platform/windows/win32/win32_render_bridge.hpp"
#include "PaintCanvasDescriptor.hpp"
#include "MaterialPropertyBlock.hpp"
#include <objbase.h>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <stdexcept>
namespace helengine::windows {
Win32PaintSurfaceFactory::Win32PaintSurfaceFactory(Win32RenderManager2D& registry,Win32RenderManager3D& materials)
    :Registry(registry),Materials(materials),Gpu(std::make_shared<Win32PaintGpu>(registry.GetGraphicsDevice(),registry.GetGraphicsContext())) {}
Win32PaintSurfaceFactory::~Win32PaintSurfaceFactory() {
    if(MaterialRoot) {Materials.ReleaseMaterial(MaterialRoot); MaterialRoot->Dispose(); delete MaterialRoot;}
}
bool Win32PaintSurfaceFactory::IsReady() {
    if(!Gpu->IsReady()) return false;
    if(!LayerShadersRegistered) {
        const auto& v=Gpu->Bytecodes[2];const auto& p=Gpu->Bytecodes[3];
        Materials.RegisterTextureLayerShaders({static_cast<const uint8_t*>(v->GetBufferPointer()),v->GetBufferSize()},
            {static_cast<const uint8_t*>(p->GetBufferPointer()),p->GetBufferSize()});
        LayerShadersRegistered=true;
    }
    return true;
}
::IPaintSurface* Win32PaintSurfaceFactory::Create(::PaintCanvasDescriptor* canvas,Array<float>* triangles) {
    if(!canvas||!canvas->IsValid()||!triangles||triangles->Length<0||triangles->Length>1860||triangles->Length%6) throw std::invalid_argument("Invalid painting surface or clip");
    auto provider=std::make_shared<Win32PaintSurfaceBackend>(Gpu,canvas);
    provider->ConfigureClip(std::span<const float>(triangles->Data,triangles->Length));
    return new Win32PaintSurface(std::move(provider),Registry,Gpu);
}
::RuntimeMaterial* Win32PaintSurfaceFactory::CreateMaterial() {
    if(!IsReady()) throw std::logic_error("Native painting shaders are not ready");
    if(!MaterialRoot) {
        const auto& vertex=Gpu->Bytecodes[2]; const auto& pixel=Gpu->Bytecodes[3];
        MaterialRoot=Materials.CreatePaintingMaterial(
            {static_cast<const uint8_t*>(vertex->GetBufferPointer()),vertex->GetBufferSize()},
            {static_cast<const uint8_t*>(pixel->GetBufferPointer()),pixel->GetBufferSize()});
    }
    return MaterialRoot->CreateInstance();
}
HeCppString Win32PaintSurfaceFactory::CreateStrokeId() {
    GUID id{}; Win32PaintGpu::Check(CoCreateGuid(&id),"Create painting stroke UUID");
    char text[37]{};
    std::snprintf(text,sizeof(text),"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",static_cast<unsigned long>(id.Data1),
        static_cast<unsigned>(id.Data2),static_cast<unsigned>(id.Data3),static_cast<unsigned>(id.Data4[0]),static_cast<unsigned>(id.Data4[1]),
        static_cast<unsigned>(id.Data4[2]),static_cast<unsigned>(id.Data4[3]),static_cast<unsigned>(id.Data4[4]),static_cast<unsigned>(id.Data4[5]),static_cast<unsigned>(id.Data4[6]),static_cast<unsigned>(id.Data4[7]));
    return HeCppString(text);
}
int64_t Win32PaintSurfaceFactory::get_FrameRetainedSnapshotBytes() {return Gpu->FrameRetainedSnapshotBytes();}
int64_t Win32PaintSurfaceFactory::get_SnapshotBaseBytes() {return Gpu->SnapshotBaseBytes;}
int64_t Win32PaintSurfaceFactory::get_SnapshotMipmapBytes() {return Gpu->SnapshotMipmapBytes;}
void Win32PaintSurfaceFactory::BindMaterial(::RuntimeMaterial* material,::RuntimeTexture* baseImage,::RuntimeTexture* overlay,::byte4 color,int32_t printedFrontSign,float overlayUvScaleX,float overlayUvScaleY) {
    auto* shader=dynamic_cast<::ShaderRuntimeMaterial*>(material);
    if(!shader||!MaterialRoot||shader->ResolveRootMaterial()!=MaterialRoot||!baseImage||!overlay||baseImage->get_IsDisposed()||overlay->get_IsDisposed()
        ||baseImage->get_IsPremultipliedAlpha()||!overlay->get_IsPremultipliedAlpha()||printedFrontSign<-1||printedFrontSign>1
        ||!std::isfinite(overlayUvScaleX)||!std::isfinite(overlayUvScaleY)||overlayUvScaleX<=0||overlayUvScaleY<=0)
        throw std::invalid_argument("Invalid painting material bindings");
    shader->get_Properties()->SetTexture("BaseImage",baseImage); shader->get_Properties()->SetTexture("Overlay",overlay);
    const float values[]={color.X/255.0f,color.Y/255.0f,color.Z/255.0f,color.W/255.0f,static_cast<float>(printedFrontSign),overlayUvScaleX,overlayUvScaleY,0};
    Array<uint8_t> bytes(sizeof(values)); std::memcpy(bytes.Data,values,sizeof(values)); shader->get_Properties()->SetConstantBufferData("PaperAppearance",&bytes);
}
}
