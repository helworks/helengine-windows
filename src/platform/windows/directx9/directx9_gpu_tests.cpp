#include "directx9_bootstrap.hpp"
#include "directx9_shader_source.hpp"
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <stdexcept>

using namespace helengine::windows;

/// Exercises the production native bootstrap and shaders against a hidden, fixture-owned GPU surface.
class DirectX9GpuFixture {
public:
    /// Creates an isolated hidden test window, never reading another application surface.
    DirectX9GpuFixture() {
        Window=CreateWindowExW(0,L"STATIC",L"Helengine DX9 isolated test",WS_POPUP,0,0,32,32,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!Window)throw std::runtime_error("DX9 fixture window creation failed.");
    }
    /// Releases the private native test window.
    ~DirectX9GpuFixture(){DestroyWindow(Window);}
    /// Creates a 720p hidden overlapped window like the Win32 frame harness before exercising the small GPU test.
    void CheckHiddenPlayer() {
        RECT size{0,0,1280,720};
        if (!AdjustWindowRect(&size,WS_OVERLAPPEDWINDOW,FALSE)) throw std::runtime_error("Cannot adjust 720p fixture window.");
        HWND player = CreateWindowExW(0,L"STATIC",L"Helengine DX9 hidden 720p",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,
            size.right-size.left,size.bottom-size.top,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if (!player) throw std::runtime_error("Cannot create hidden 720p test window.");
        try {
            DirectX9Bootstrap bootstrap(player,1280,720);
            Microsoft::WRL::ComPtr<IDirect3DSurface9> backbuffer;
            DirectX9Bootstrap::Check(bootstrap.GetDevice()->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,backbuffer.GetAddressOf()),"GetBackBuffer");
            D3DSURFACE_DESC desc{};
            DirectX9Bootstrap::Check(backbuffer->GetDesc(&desc),"GetDesc");
            if (IsWindowVisible(player) || desc.Width!=1280 || desc.Height!=720)
                throw std::runtime_error("DX9 hidden 720p target mismatch.");
        } catch (...) { DestroyWindow(player); throw; }
        DestroyWindow(player);
        std::puts("DX9 hidden 1280x720 passed");
    }
    /// Checks indexed geometry, UV, tint, binary opacity, blend and changed vertex data through readback.
    void Run() {
        DirectX9Bootstrap bootstrap(Window,32,32);auto* device=bootstrap.GetDevice();
        Microsoft::WRL::ComPtr<ID3DBlob> vs,ps,error;
        DirectX9Bootstrap::Check(D3DCompile(DirectX9ShaderSource,std::strlen(DirectX9ShaderSource),"DX9Test",nullptr,nullptr,"VS","vs_3_0",D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY,0,vs.GetAddressOf(),error.GetAddressOf()),"Compile VS");
        DirectX9Bootstrap::Check(D3DCompile(DirectX9ShaderSource,std::strlen(DirectX9ShaderSource),"DX9Test",nullptr,nullptr,"PS","ps_3_0",D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY,0,ps.GetAddressOf(),error.ReleaseAndGetAddressOf()),"Compile PS");
        Microsoft::WRL::ComPtr<IDirect3DVertexShader9> vertex;Microsoft::WRL::ComPtr<IDirect3DPixelShader9> pixel;
        DirectX9Bootstrap::Check(device->CreateVertexShader(static_cast<DWORD*>(vs->GetBufferPointer()),vertex.GetAddressOf()),"Create VS");
        DirectX9Bootstrap::Check(device->CreatePixelShader(static_cast<DWORD*>(ps->GetBufferPointer()),pixel.GetAddressOf()),"Create PS");
        Microsoft::WRL::ComPtr<IDirect3DTexture9> texture;
        DirectX9Bootstrap::Check(device->CreateTexture(2,1,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,texture.GetAddressOf(),nullptr),"Create texture");
        D3DLOCKED_RECT mapped{};DirectX9Bootstrap::Check(texture->LockRect(0,&mapped,nullptr,0),"Lock texture");
        auto* texels=static_cast<DWORD*>(mapped.pBits);texels[0]=0x7fffffff;texels[1]=0x80ffffff;
        DirectX9Bootstrap::Check(texture->UnlockRect(0),"Unlock texture");
        struct Vertex {float X,Y,Z,NX,NY,NZ,U,V;};
        Vertex vertices[]={{-1,-1,.5f,0,0,1,.75f,.5f},{-1,1,.5f,0,0,1,.75f,.5f},{1,-1,.5f,0,0,1,.75f,.5f},{1,1,.5f,0,0,1,.75f,.5f}};
        const WORD indices[]={0,1,2,2,1,3};
        Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> vb;Microsoft::WRL::ComPtr<IDirect3DIndexBuffer9> ib;
        DirectX9Bootstrap::Check(device->CreateVertexBuffer(sizeof(vertices),D3DUSAGE_WRITEONLY,D3DFVF_XYZ|D3DFVF_NORMAL|D3DFVF_TEX1,D3DPOOL_MANAGED,vb.GetAddressOf(),nullptr),"Create VB");
        DirectX9Bootstrap::Check(device->CreateIndexBuffer(sizeof(indices),D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_MANAGED,ib.GetAddressOf(),nullptr),"Create IB");
        void* data=nullptr;DirectX9Bootstrap::Check(ib->Lock(0,0,&data,0),"Lock IB");std::memcpy(data,indices,sizeof(indices));DirectX9Bootstrap::Check(ib->Unlock(),"Unlock IB");
        Microsoft::WRL::ComPtr<IDirect3DSurface9> readback;
        DirectX9Bootstrap::Check(device->CreateOffscreenPlainSurface(32,32,D3DFMT_X8R8G8B8,D3DPOOL_SYSTEMMEM,readback.GetAddressOf(),nullptr),"Create readback");
        for(int test=0;test<5;++test) {
            for(auto& v:vertices){v.U=test==1?.25f:.75f;v.X=test==4?v.X+3:v.X;}
            DirectX9Bootstrap::Check(vb->Lock(0,0,&data,0),"Lock pose VB");std::memcpy(data,vertices,sizeof(vertices));DirectX9Bootstrap::Check(vb->Unlock(),"Unlock pose VB");
            if(!bootstrap.Begin())throw std::runtime_error("Test device was lost.");
            DirectX9Bootstrap::Check(device->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff000000,1,0),"Clear");
            const float identity[]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
            device->SetVertexShader(vertex.Get());device->SetPixelShader(pixel.Get());device->SetFVF(D3DFVF_XYZ|D3DFVF_NORMAL|D3DFVF_TEX1);
            device->SetVertexShaderConstantF(0,identity,4);device->SetVertexShaderConstantF(4,identity,4);device->SetVertexShaderConstantF(8,identity,4);
            const float lights[32]{};const float unlit[]{1,0,0,0};device->SetVertexShaderConstantF(12,lights,8);device->SetVertexShaderConstantF(20,unlit,1);
            // Use exact UNORM8 color codes. 0.5 lies between 127 and 128 and can round either way.
            // Keep the mask at 128/255 and the two test texels at 127/255 and 128/255.
            const float tint[]{1,128.f/255.f,64.f/255.f,test==2?.5f:1.f};const float alpha[]{test==3?0.f:1.f,128.f/255.f,0,0};
            device->SetPixelShaderConstantF(0,tint,1);device->SetPixelShaderConstantF(1,alpha,1);
            device->SetTexture(0,texture.Get());device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_POINT);device->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_POINT);
            device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);device->SetRenderState(D3DRS_ZENABLE,TRUE);device->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
            device->SetRenderState(D3DRS_ALPHABLENDENABLE,test==3);device->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);device->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
            device->SetStreamSource(0,vb.Get(),0,sizeof(Vertex));device->SetIndices(ib.Get());
            DirectX9Bootstrap::Check(device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,0,0,4,0,2),"Indexed draw");
            bootstrap.End(false);bootstrap.ReadBackbuffer(readback.Get());
            DirectX9Bootstrap::Check(readback->LockRect(&mapped,nullptr,D3DLOCK_READONLY),"Lock readback");
            const DWORD actual=*(reinterpret_cast<DWORD*>(static_cast<uint8_t*>(mapped.pBits)+16*mapped.Pitch)+16)&0xffffff;
            DirectX9Bootstrap::Check(readback->UnlockRect(),"Unlock readback");
            const DWORD expected=test==0?0xff8040:test==3?0x804020:0;
            if(actual!=expected) {char message[160];std::snprintf(message,sizeof(message),"DX9 GPU test %d pixel %06lX expected %06lX",test,actual,expected);throw std::runtime_error(message);}
            std::printf("DX9 GPU test=%d pixel=%06lX passed\n",test,actual);
        }
        bootstrap.Resize(48,48);
        if(!bootstrap.Begin())throw std::runtime_error("Device lost after resize.");
        bootstrap.End(false);
        std::puts("DX9 GPU managed buffers survived resize passed");
    }
private:
    /// Owns only this fixture's hidden window.
    HWND Window=nullptr;
};

/// Returns test failures through stderr and exit code, without graphical error dialogs.
int main() {
    try {
        DirectX9GpuFixture fixture;
        fixture.CheckHiddenPlayer();
        fixture.Run();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    } catch (...) {
        std::fputs("Unknown native DX9 GPU test failure\n", stderr);
        return 2;
    }
}
