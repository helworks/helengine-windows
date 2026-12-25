#pragma once
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string_view>

namespace helengine::windows {
    /// Validates SDK upload boundaries and preserves authored bytes during native pixel transfer.
    class DirectX9CpuTransfer {
    public:
        /// Quantizes a camera clear to nearest even just like the UNORM attachment. Handles NaN as zero.
        static uint32_t Unorm8(float value) {
            if (!(value > 0.f)) return 0;
            if (value >= 1.f) return 255;
            const float scaled = value * 255.f;
            const uint32_t whole = static_cast<uint32_t>(scaled);
            const float fraction = scaled - static_cast<float>(whole);
            return whole + (fraction > 0.5f || (fraction == 0.5f && (whole & 1u)));
        }
        /// Packs camera RGBA into D3DCOLOR without the SDK macro's per-channel truncation.
        static uint32_t CameraClear(float red, float green, float blue, float alpha) {
            return (Unorm8(alpha) << 24) | (Unorm8(red) << 16) | (Unorm8(green) << 8) | Unorm8(blue);
        }
        /// Maps the last float4 in the standard TransformBuffer. Shadow reception is X and unlit is W.
        static void MaterialFlags(float* destination, bool unlit) {
            if (!destination) throw std::invalid_argument("A material flag register is required.");
            destination[0] = destination[1] = destination[2] = 0.f;
            destination[3] = unlit ? 1.f : 0.f;
        }
        /// Only the four standard point-shadow inputs are inactive cube samplers in the unlit path.
        static bool StandardShadowCube(std::string_view name, int slot) {
            return slot>=2 && slot<=5 && name.size()==19 && name.substr(0,18)=="pointShadowTexture" &&
                name.back()==static_cast<char>('0' + slot - 2);
        }
        /// Stores the engine's row-vector matrix in the column-major register layout used by authored HLSL.
        static void ColumnMajorMatrix(float* destination,const float* rowMajor) {
            for(int row=0;row<4;++row)for(int column=0;column<4;++column)destination[column*4+row]=rowMajor[row*4+column];
        }
        /// Rejects a changed skeletal vertex count or partially supplied normal/UV channel before locking the live buffer.
        static bool CompatiblePose(uint32_t expected,int64_t positions,int64_t normals,int64_t uv) {
            return expected>0 && positions==expected && normals==expected && (uv==0 || uv==expected);
        }
        /// Copies RGBA bytes to D3D9 BGRA storage without changing opacity or touching pitch padding.
        static void RgbaToBgra(uint8_t* destination,int destinationPitch,const uint8_t* source,int sourcePitch,int width,int height) {
            if(!destination || !source || width<=0 || height<=0 || int64_t(width)*4>destinationPitch || int64_t(width)*4>sourcePitch)
                throw std::invalid_argument("DX9 pixel transfer requires valid buffers and row pitches.");
            for(int y=0;y<height;++y) for(int x=0;x<width;++x) {
                auto* d=destination+int64_t(y)*destinationPitch+4*x;const auto* s=source+int64_t(y)*sourcePitch+4*x;
                d[0]=s[2];d[1]=s[1];d[2]=s[0];d[3]=s[3];
            }
        }
        /// Intersects a nested UI clip in physical pixel space, retaining an empty rectangle when disjoint.
        static void IntersectClip(long* result,const long* parent,const long* child) {
            result[0]=std::max(parent[0],child[0]);result[1]=std::max(parent[1],child[1]);
            result[2]=std::max(result[0],std::min(parent[2],child[2]));result[3]=std::max(result[1],std::min(parent[3],child[3]));
        }
    };
}
