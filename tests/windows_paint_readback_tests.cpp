#include "platform/windows/painting/win32_paint_surface_backend.hpp"
#include "platform/windows/win32/win32_texture_readback.hpp"
#include "PaintCanvasDescriptor.hpp"
#include "PaintRasterBase.hpp"
#include <iostream>
#include <chrono>
#include <thread>
using namespace helengine::windows;
/// Fails the focused GPU regression with a specific violated pixel contract.
void Require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
/// Waits only in the test harness, flushing submitted copies while production Advance remains nonblocking.
void Await(Win32TextureReadback& operation,ID3D11DeviceContext* context){
    context->Flush();const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(operation.get_Status()==TextureReadbackStatus::Pending){operation.Advance();Require(std::chrono::steady_clock::now()<limit,"readback timeout");std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    Require(operation.get_Status()==TextureReadbackStatus::Succeeded,"readback failed");
}
/// Verifies actual D3D11 pixels for hard/soft brushes, face-fill clipping, erasure and bounded nonblocking readback.
int main(){try{
    {Array<uint8_t> bytes(4);bytes.Data[0]=13;bytes.Data[1]=29;bytes.Data[2]=41;bytes.Data[3]=63;
     PaintRasterBase original(1,1,&bytes);auto* lease=original.Retain();bytes.Data[0]=0;original.Dispose();
     Require(lease->GetByte(0)==13&&lease->GetByte(3)==63,"native raster lease survives original disposal without borrowing caller pixels");lease->Dispose();delete lease;}
    Microsoft::WRL::ComPtr<ID3D11Device> device;Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;D3D_FEATURE_LEVEL level;
    Require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,&level,&context)),"create WARP device");
    auto gpu=std::make_shared<Win32PaintGpu>(device.Get(),context.Get());
    const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    while(!gpu->IsReady()){Require(std::chrono::steady_clock::now()<limit,"shader timeout");std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    PaintCanvasDescriptor canvas;canvas.Width=canvas.Height=canvas.PixelWidth=canvas.PixelHeight=32;canvas.MaxSamples=100;canvas.MaxStamps=1024;canvas.MaxStrokes=100;
    {
        Win32PaintSurfaceBackend restored(gpu,&canvas);Array<uint8_t> pixels(32*32*4);
        for(int i=0;i<pixels.Length;i+=4){pixels.Data[i]=17;pixels.Data[i+1]=31;pixels.Data[i+2]=63;pixels.Data[i+3]=127;}
        restored.RestoreRaster(&pixels,32,32,7);auto* visible=restored.PreviewTexture();Require(visible!=nullptr,"restored raster preview");
        Win32TextureReadback exact(device.Get(),context.Get(),visible,0,0,32,32,true);Await(exact,context.Get());
        Require(std::equal(pixels.Data,pixels.Data+pixels.Length,exact.get_Pixels()->Data),"raster restoration preserves every premultiplied byte");
        const float rectangle[]={0,0,1,0,0,1,1,0,1,1,0,1};restored.ConfigureClip(rectangle);
        Array<PaintStamp> erase(1);erase.Data[0].Radius=1;erase.Data[0].Opacity=1;erase.Data[0].FillCanvas=true;
        restored.Append(&erase,1,PaintBlendMode::Erase,8);visible=restored.PreviewTexture();
        Win32TextureReadback cleared(device.Get(),context.Get(),visible,0,0,1,1,true);Await(cleared,context.Get());
        Require(cleared.get_Pixels()->Data[3]==0,"eraser operates on restored paint base");
    }
    Win32PaintSurfaceBackend surface(gpu,&canvas);const float clip[]={0,0,1,0,0,1,1,0,1,1,0,1};surface.ConfigureClip(clip);
    Array<PaintStamp> marks(1);auto& stamp=marks.Data[0];stamp.X=16;stamp.Y=16;stamp.Radius=12;stamp.Red=1;stamp.Green=0;stamp.Blue=0;stamp.Opacity=1;stamp.Blur=0;
    surface.Append(&marks,1,PaintBlendMode::Paint,1);auto* texture=surface.PreviewTexture();Require(texture!=nullptr,"missing preview");
    Win32TextureReadback hard(device.Get(),context.Get(),texture,0,0,32,32,true);Await(hard,context.Get());
    Require(hard.get_Pixels()->Data[(16*32+16)*4]==255 && hard.get_Pixels()->Data[3]==0,"hard brush coverage");
    surface.Reset(2);stamp.Blur=1;surface.Append(&marks,1,PaintBlendMode::Paint,2);texture=surface.PreviewTexture();
    Win32TextureReadback soft(device.Get(),context.Get(),texture,0,0,32,32,true);Await(soft,context.Get());
    Require(soft.get_Pixels()->Data[(16*32+23)*4+3]<hard.get_Pixels()->Data[(16*32+23)*4+3],"blur must soften actual GPU coverage");
    surface.Reset(3);stamp.FillCanvas=true;stamp.Radius=1;stamp.Opacity=.5;surface.Append(&marks,1,PaintBlendMode::Paint,3);texture=surface.PreviewTexture();
    Win32TextureReadback filled(device.Get(),context.Get(),texture,0,0,32,32,true);Await(filled,context.Get());
    Require(filled.get_Pixels()->Data[3]>=127 && filled.get_Pixels()->Data[4095]>=127,"bucket must fill whole face including corners");
    surface.Append(&marks,1,PaintBlendMode::Erase,4);texture=surface.PreviewTexture();
    Win32TextureReadback erased(device.Get(),context.Get(),texture,3,5,7,9,true);Await(erased,context.Get());
    Require(erased.get_Pixels()->Length==7*9*4 && erased.get_Pixels()->Data[3]>=63 && erased.get_Pixels()->Data[3]<=65,"erase, crop or row pitch");
    // Hold all shared submission slots without completing their events, deterministically simulating GPU backpressure.
    std::vector<int64_t> held;
    while(gpu->HasCapacity()) { auto ticket=gpu->Begin(texture,false);Require(ticket!=0,"reserve saturated queue slot");held.push_back(ticket); }
    Require(!held.empty(),"test did not hold any GPU slots");
    stamp.Opacity=1;stamp.FillCanvas=true;stamp.Red=0;stamp.Green=1;
    surface.Append(&marks,1,PaintBlendMode::Paint,5);
    Require(surface.PreviewTexture()==texture,"pending paint must retain visible ink instead of returning an empty preview");
    Require(surface.AcquireSnapshot(5,true)==0,"pending paint must not publish an incomplete canonical snapshot");
    Win32TextureReadback delayed(device.Get(),context.Get(),texture,3,5,7,9,true);Await(delayed,context.Get());
    Require(delayed.get_Pixels()->Data[3]>=63&&delayed.get_Pixels()->Data[3]<=65,"queue pressure changed already visible ink");
    Win32PaintSurfaceBackend fresh(gpu,&canvas);fresh.ConfigureClip(clip);
    Require(fresh.PreviewTexture()==nullptr,"uninitialized target must not be exposed while its clear is pending");
    for(auto ticket:held){gpu->End(ticket);gpu->Release(ticket,false);}
    const auto resumeLimit=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(!gpu->HasCapacity()){Require(std::chrono::steady_clock::now()<resumeLimit,"queue did not drain");std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    Require(surface.PreviewTexture()==texture,"accepted paint did not resume on the existing visible target");
    Win32TextureReadback resumed(device.Get(),context.Get(),texture,3,5,7,9,true);Await(resumed,context.Get());
    Require(resumed.get_Pixels()->Data[0]==0&&resumed.get_Pixels()->Data[1]==255&&resumed.get_Pixels()->Data[3]==255,"deferred paint was lost or applied incorrectly");
    std::cout<<"Windows GPU: saturated queue preserves preview, blocks incomplete snapshots and resumes accepted paint.\n";
    erased.Cancel();Require(erased.get_Status()==TextureReadbackStatus::Canceled && erased.get_Pixels()==nullptr,"cancel invalidates pixels");
    Win32TextureReadback retained(device.Get(),context.Get(),texture,0,0,1,1,true);surface.Suspend();Await(retained,context.Get());
    Require(retained.get_IsPremultipliedAlpha() && retained.get_Pixels()->Data[3]>0,"readback survives source release");
    std::cout<<"Windows GPU: hard/soft brush, bucket, erase, crop, cancel and source lifetime passed.\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
