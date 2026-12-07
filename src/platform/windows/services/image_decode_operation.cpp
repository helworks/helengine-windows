#include "image_decode_operation.hpp"
#include "TextureAssetColorFormat.hpp"
#include "TextureAssetAlphaPrecision.hpp"
#include <algorithm>
#include <stdexcept>

namespace helengine::windows {
WindowsImageDecodeOperation::WindowsImageDecodeOperation(std::shared_ptr<ImageDecodeRequest> request):Request(std::move(request)),OwnerThread(std::this_thread::get_id()) {if(!Request) throw std::invalid_argument("Image decode request is required.");}
WindowsImageDecodeOperation::~WindowsImageDecodeOperation() {if(Request) Request->Cancel();}
void WindowsImageDecodeOperation::CheckThread() const {if(std::this_thread::get_id()!=OwnerThread) throw std::logic_error("Image decode operations must be consumed on their initiating thread.");}
void WindowsImageDecodeOperation::Advance() {
    CheckThread(); if(Status!=::ImageDecodeStatus::Pending||!Request) return;
    if(Request->IsCanceled()) {Cancel();return;}
    if(!Request->IsReady()) return;
    auto result=Request->TakeResult();
    if(Request->IsCanceled()) {Cancel();return;}
    if(!result.Error.empty()) {Message=result.Error;Status=::ImageDecodeStatus::Failed;Request.reset();return;}
    try {
        GeneratedDisposableOwner<::TextureAsset> image(new ::TextureAsset());
        auto bytes=std::make_unique<Array<uint8_t>>(static_cast<int32_t>(result.Pixels.size()));
        std::copy(result.Pixels.begin(),result.Pixels.end(),bytes->Data);
        image->Width=static_cast<uint16_t>(result.Width); image->Height=static_cast<uint16_t>(result.Height);
        image->ColorFormat=::TextureAssetColorFormat::Rgba32; image->AlphaPrecision=::TextureAssetAlphaPrecision::A8; image->IsEngineOwned=true; image->Colors=bytes.release();
        Image=std::move(image); Status=::ImageDecodeStatus::Succeeded;
    } catch(const std::exception& error) {Message=error.what();Status=::ImageDecodeStatus::Failed;Request.reset();}
}
void WindowsImageDecodeOperation::Cancel() {CheckThread();if(Request) Request->Cancel();Image.reset();Request.reset();Message=HeCppString();Status=::ImageDecodeStatus::Canceled;}
void WindowsImageDecodeOperation::Dispose() {Cancel();Request.reset();}
}
