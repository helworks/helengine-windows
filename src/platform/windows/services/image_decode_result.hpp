#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace helengine::windows {
/// <summary>Native-only completed top-down, tightly packed sRGB RGBA8 result, with straight alpha and no partial failure pixels.</summary>
struct ImageDecodeResult final {
    /// <summary>Contains actionable failure detail, or is empty for a complete image.</summary>
    std::string Error;
    /// <summary>Contains the orientation-correct output width and height.</summary>
    int Width=0;
    /// <summary>Contains the orientation-correct bounded output height.</summary>
    int Height=0;
    /// <summary>Owns exactly Width*Height*4 bytes on success.</summary>
    std::vector<uint8_t> Pixels;
};
}
