#include "platform/windows/directx11/directx11_raw_texture_upload.hpp"
#include <cstdio>
#include <stdexcept>
#include <vector>
#include <cstring>

namespace helengine::windows {
    /// <summary>Validates the real raw-upload path on a device without opening a window or accessing user artwork.</summary>
    class RawTextureUploadTests {
        /// <summary>Fails immediately with the violated resource or pixel invariant.</summary>
        static void Require(bool condition,const char* message) { if(!condition)throw std::runtime_error(message); }
    public:
        /// <summary>Checks complete NPOT/1x1 mip chains, level-zero bytes, filtered alpha and the nonmipped path.</summary>
        static void Run() {
            Microsoft::WRL::ComPtr<ID3D11Device> device; Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
            Require(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)),"Device creation failed");
            for(UINT width : {1u,8u,13u})for(bool mipmapped : {false,true}) {
                const UINT height=width==1?1:7;
                std::vector<uint8_t> pixels(width*height*4);
                for(size_t i=0;i<pixels.size();i+=4) { pixels[i]=24;pixels[i+1]=96;pixels[i+2]=180;pixels[i+3]=128; }
                Microsoft::WRL::ComPtr<ID3D11Texture2D> texture; Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
                Require(SUCCEEDED(DirectX11RawTextureUpload::Create(device.Get(),context.Get(),width,height,pixels.data(),mipmapped,texture,view)),"Raw upload failed");
                D3D11_TEXTURE2D_DESC description{}; texture->GetDesc(&description);
                UINT expected=1; if(mipmapped)for(UINT edge=width>height?width:height;edge>1;edge>>=1)++expected;
                Require(description.MipLevels==expected,"Mip chain incomplete");
                D3D11_SHADER_RESOURCE_VIEW_DESC srv{};view->GetDesc(&srv);Require(srv.Texture2D.MipLevels==expected,"SRV hides mip levels");
                description.Usage=D3D11_USAGE_STAGING;description.BindFlags=0;description.MiscFlags=0;description.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
                Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
                Require(SUCCEEDED(device->CreateTexture2D(&description,nullptr,&staging)),"Staging failed");context->CopyResource(staging.Get(),texture.Get());
                for(UINT mip=0;mip<expected;++mip) {
                    D3D11_MAPPED_SUBRESOURCE map{};Require(SUCCEEDED(context->Map(staging.Get(),mip,D3D11_MAP_READ,0,&map)),"Mip readback failed");
                    UINT w=width>>mip,h=height>>mip;if(!w)w=1;if(!h)h=1;
                    for(UINT y=0;y<h;++y)for(UINT x=0;x<w;++x) {
                        const auto* pixel=static_cast<const uint8_t*>(map.pData)+y*map.RowPitch+x*4;
                        Require(std::memcmp(pixel,pixels.data(),4)==0,"Mip generation changed constant RGBA/alpha");
                    }
                    context->Unmap(staging.Get(),mip);
                }
            }
            std::puts("PASS raw texture upload: full mip chains, NPOT/1x1, exact authored color/alpha, nonmipped path");
        }
    };
}
/// <summary>Runs the native upload regression with explicit failure reporting.</summary>
int main(){try{helengine::windows::RawTextureUploadTests::Run();return 0;}catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}}
