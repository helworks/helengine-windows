#include "directx9_shader_source.hpp"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>

/// Compiles both real SM3 shader entry points without creating a window or initializing a GPU.
int main() {
    for(int stage=0;stage<2;++stage) {
        Microsoft::WRL::ComPtr<ID3DBlob> output,error;
        const HRESULT result=D3DCompile(helengine::windows::DirectX9ShaderSource,std::strlen(helengine::windows::DirectX9ShaderSource),"HelengineDX9",nullptr,nullptr,stage?"PS":"VS",stage?"ps_3_0":"vs_3_0",D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY,0,output.GetAddressOf(),error.GetAddressOf());
        if(FAILED(result)){std::fprintf(stderr,"%s\n",error?static_cast<const char*>(error->GetBufferPointer()):"Shader compilation failed");return 1;}
        std::printf("DX9 shader=%s bytes=%zu passed\n",stage?"PS":"VS",output->GetBufferSize());
    }
    return 0;
}
