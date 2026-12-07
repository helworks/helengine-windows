#include "image_decode_backend.hpp"
#include "image_decode_operation.hpp"

namespace helengine::windows {
::IImageDecodeOperation* WindowsImageDecodeBackend::BeginDecode(Array<uint8_t>* encoded,int32_t dimension,int32_t pixels) {
    return new WindowsImageDecodeOperation(Worker.Begin(encoded?encoded->Data:nullptr,encoded&&encoded->Length>0?static_cast<size_t>(encoded->Length):0,dimension,pixels));
}
}
