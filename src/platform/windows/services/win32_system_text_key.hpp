#pragma once
#include <array>
#include <cstdint>
#include <string>
namespace helengine::windows {
/// Builds exact process-local text identities without locale-sensitive number formatting or structure padding.
class Win32SystemTextKey final {
public:
    /// Encodes all shaping and raster inputs; text occupies the tail after the fixed-size numeric prefix.
    static std::string Create(const std::string& text,int role,int weight,bool rounded,float point,
                              float scale,int width,bool wrap,int alignment,bool clipped,
                              float x,float y,float w,float h) {
        const std::array<int32_t,7> integers={role,weight,rounded?1:0,width,wrap?1:0,alignment,clipped?1:0};
        const std::array<float,6> scalars={point,scale,x,y,w,h};
        std::string key;
        key.reserve(sizeof(integers)+sizeof(scalars)+text.size());
        key.append(reinterpret_cast<const char*>(integers.data()),sizeof(integers));
        key.append(reinterpret_cast<const char*>(scalars.data()),sizeof(scalars));
        key.append(text);
        return key;
    }
};
}
