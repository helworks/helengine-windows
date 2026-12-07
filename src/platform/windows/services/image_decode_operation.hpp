#pragma once
#include "IImageDecodeOperation.hpp"
#include "ImageDecodeStatus.hpp"
#include "TextureAsset.hpp"
#include "generated_disposable_deleter.hpp"
#include "image_decode_request.hpp"
#include <thread>

namespace helengine::windows {
/// <summary>Materializes a completed native image exclusively on its initiating thread and owns its borrowed generated asset.</summary>
class WindowsImageDecodeOperation final : public ::IImageDecodeOperation {
public:
    /// <summary>Owns a cancelable native request without borrowing the backend wrapper.</summary>
    explicit WindowsImageDecodeOperation(std::shared_ptr<ImageDecodeRequest> request);
    /// <summary>Cancels background publication and releases generated pixels without waiting for the worker.</summary>
    ~WindowsImageDecodeOperation() override;
    /// <summary>Returns the last explicitly advanced lifecycle state.</summary>
    ::ImageDecodeStatus get_Status() override { CheckThread(); return Status; }
    /// <summary>Returns diagnostic text only for a failed operation.</summary>
    HeCppString get_ErrorMessage() override { CheckThread(); return Message; }
    /// <summary>Borrows the generated RGBA32/A8 asset until cancellation or disposal.</summary>
    ::TextureAsset* get_Image() override { CheckThread(); return Image.get(); }
    /// <summary>Copies already decoded bytes into a generated asset without decoding or waiting for native work.</summary>
    void Advance() override;
    /// <summary>Invalidates even a published success and releases its owned pixel backing.</summary>
    void Cancel() override;
    /// <summary>Cancels and releases the request; repeated disposal is harmless.</summary>
    void Dispose() override;
private:
    /// <summary>Rejects consuming the generated result from a background thread.</summary>
    void CheckThread() const;
    /// <summary>Retains native state and its buffer reservation through generated publication.</summary>
    std::shared_ptr<ImageDecodeRequest> Request;
    /// <summary>Identifies the thread permitted to materialize/access generated data.</summary>
    std::thread::id OwnerThread;
    /// <summary>Stores the last initiating-thread lifecycle state.</summary>
    ::ImageDecodeStatus Status=::ImageDecodeStatus::Pending;
    /// <summary>Owns generated pixel backing with explicit Dispose before wrapper deletion.</summary>
    GeneratedDisposableOwner<::TextureAsset> Image;
    /// <summary>Stores an explicit decode or materialization failure.</summary>
    HeCppString Message;
};
}
