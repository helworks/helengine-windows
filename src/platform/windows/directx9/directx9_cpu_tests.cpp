#include "directx9_cpu_transfer.hpp"
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>

/// Checks production pixel transfer padding, channel ordering, cutoff bytes and nested/disjoint HUD clipping without a GPU.
int main() {
    try {
        float flags[]{9,8,7,6};
        using Transfer = helengine::windows::DirectX9CpuTransfer;
        if (Transfer::CameraClear(.014f, .018f, .019f, 1.f) != 0xff040505u ||
            Transfer::CameraClear(-1.f, 4.f, .5f, 0.f) != 0x0000ff80u ||
            Transfer::Unorm8(.5f / 255.f) != 0 || Transfer::Unorm8(1.5f / 255.f) != 2 ||
            Transfer::Unorm8(std::numeric_limits<float>::quiet_NaN()) != 0)
            throw std::runtime_error("Camera UNORM rounding, clamping, or byte order changed.");
        for (uint32_t value = 0; value <= 255; ++value) {
            if (Transfer::Unorm8(static_cast<float>(value) / 255.f) != value)
                throw std::runtime_error("A representable UNORM8 value did not round-trip.");
        }
        Transfer::MaterialFlags(flags, true);
        if (flags[0]!=0 || flags[1]!=0 || flags[2]!=0 || flags[3]!=1) throw std::runtime_error("Unlit must be materialFlags.w");
        Transfer::MaterialFlags(flags, false);
        if (flags[0]!=0 || flags[1]!=0 || flags[2]!=0 || flags[3]!=0) throw std::runtime_error("Stale unlit flag.");
        if (!Transfer::StandardShadowCube("pointShadowTexture0",2) || !Transfer::StandardShadowCube("pointShadowTexture3",5) ||
            Transfer::StandardShadowCube("pointShadowTexture2",2) || Transfer::StandardShadowCube("pointShadowTexture4",6) ||
            Transfer::StandardShadowCube("environment",3)) throw std::runtime_error("Incorrect standard shadow sampler scope.");
        const float matrix[]{1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};float columnMajor[16];
        helengine::windows::DirectX9CpuTransfer::ColumnMajorMatrix(columnMajor,matrix);
        if(columnMajor[0]!=1 || columnMajor[1]!=5 || columnMajor[3]!=13 || columnMajor[4]!=2 || columnMajor[15]!=16)throw std::runtime_error("Core column-major material matrix layout differs.");
        const uint8_t rgba[]{10,20,30,127,40,50,60,128,99,99,99,99,70,80,90,255,1,2,3,0,99,99,99,99};
        uint8_t output[32];std::memset(output,0xcd,sizeof(output));
        helengine::windows::DirectX9CpuTransfer::RgbaToBgra(output,16,rgba,12,2,2);
        if(output[0]!=30 || output[2]!=10 || output[3]!=127 || output[7]!=128 || output[8]!=0xcd || output[16]!=90 || output[23]!=0 || output[24]!=0xcd)
            throw std::runtime_error("RGBA transfer changed channels, opacity or padding.");
        bool rejected=false;try{helengine::windows::DirectX9CpuTransfer::RgbaToBgra(output,7,rgba,12,2,2);}catch(const std::invalid_argument&){rejected=true;}
        if(!rejected)throw std::runtime_error("Short pixel row was accepted.");
        if(!helengine::windows::DirectX9CpuTransfer::CompatiblePose(17,17,17,17) || !helengine::windows::DirectX9CpuTransfer::CompatiblePose(17,17,17,0) ||
            helengine::windows::DirectX9CpuTransfer::CompatiblePose(17,18,18,18) || helengine::windows::DirectX9CpuTransfer::CompatiblePose(17,17,16,17) || helengine::windows::DirectX9CpuTransfer::CompatiblePose(17,17,17,16))
            throw std::runtime_error("Skeletal pose channel compatibility failed.");
        const long outer[]{2,3,20,21},inner[]{0,5,12,30},disjoint[]{30,40,50,60};long result[4];
        helengine::windows::DirectX9CpuTransfer::IntersectClip(result,outer,inner);
        if(result[0]!=2 || result[1]!=5 || result[2]!=12 || result[3]!=21)throw std::runtime_error("Nested HUD clip differs.");
        helengine::windows::DirectX9CpuTransfer::IntersectClip(result,outer,disjoint);
        if(result[0]!=result[2] || result[1]!=result[3])throw std::runtime_error("Disjoint HUD clip is not empty.");
        std::puts("DX9 CPU RGBA bytes, pitch, rejected short rows, pose channel validation, nested HUD and disjoint HUD passed");return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
