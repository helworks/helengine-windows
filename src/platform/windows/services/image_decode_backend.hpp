#pragma once
#include "IImageDecodeBackend.hpp"
#include "image_decode_worker.hpp"

namespace helengine::windows {
/// <summary>Supplies the generic engine image service with bounded asynchronous Windows WIC thumbnails.</summary>
class WindowsImageDecodeBackend final : public ::IImageDecodeBackend {
public:
    /// <summary>Starts the native serial worker without retaining any generated objects.</summary>
    WindowsImageDecodeBackend()=default;
    /// <summary>Invalidates native requests without waiting for WIC completion.</summary>
    ~WindowsImageDecodeBackend() override=default;
    /// <summary>Copies the borrowed generated array before returning an owned polling operation.</summary>
    ::IImageDecodeOperation* BeginDecode(Array<uint8_t>* encoded,int32_t maximumDimension,int32_t maximumPixels) override;
private:
    /// <summary>Owns shared-state background decoding and service buffer reservations.</summary>
    ImageDecodeWorker Worker;
};
}
