#include "image_decode_worker.hpp"
#include "windows_com_apartment.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <stdexcept>
#include <thread>

namespace helengine::windows {
namespace {
using Microsoft::WRL::ComPtr;
/// Constructs a terminal failure without exposing partial pixels.
ImageDecodeResult Failure(const std::string& message) { ImageDecodeResult result;result.Error=message;return result; }
/// Checks complete single-image PNG framing before WIC, which otherwise tolerates APNG and truncated inputs.
bool CompletePng(const std::vector<uint8_t>& bytes) {
    const uint8_t signature[]={137,80,78,71,13,10,26,10};
    if(bytes.size()<8||!std::equal(signature,signature+8,bytes.begin())) return false;
    size_t offset=8;bool data=false,header=false;
    while(offset+12<=bytes.size()) {
        const uint32_t length=(uint32_t(bytes[offset])<<24)|(uint32_t(bytes[offset+1])<<16)|(uint32_t(bytes[offset+2])<<8)|bytes[offset+3];
        if(length>bytes.size()-offset-12) return false;
        const std::string type(reinterpret_cast<const char*>(bytes.data()+offset+4),4);
        if(!header) {if(type!="IHDR"||length!=13) return false;header=true;}
        if(type=="acTL") return false;
        if(type=="IDAT") data=true;
        if(type=="IEND") return length==0&&data&&offset+12==bytes.size();
        offset+=static_cast<size_t>(length)+12;
    }
    return false;
}
/// Reads a checked TIFF short using the embedded EXIF byte order.
uint16_t TiffShort(const uint8_t* value,bool little) {return little?uint16_t(value[0])|(uint16_t(value[1])<<8):(uint16_t(value[0])<<8)|value[1];}
/// Reads a checked TIFF offset using the embedded EXIF byte order.
uint32_t TiffLong(const uint8_t* value,bool little) {return little?uint32_t(value[0])|(uint32_t(value[1])<<8)|(uint32_t(value[2])<<16)|(uint32_t(value[3])<<24):(uint32_t(value[0])<<24)|(uint32_t(value[1])<<16)|(uint32_t(value[2])<<8)|value[3];}
/// Reads PNG eXIf orientation directly because supported Windows WIC versions omit this metadata reader.
unsigned PngOrientation(const std::vector<uint8_t>& bytes) {
    size_t offset=8;unsigned orientation=1;bool seen=false;
    while(offset+12<=bytes.size()) {
        const uint32_t length=(uint32_t(bytes[offset])<<24)|(uint32_t(bytes[offset+1])<<16)|(uint32_t(bytes[offset+2])<<8)|bytes[offset+3];
        if(length>bytes.size()-offset-12)return 0;
        if(std::equal(bytes.begin()+offset+4,bytes.begin()+offset+8,"eXIf")) {
            if(seen||length<8)return 0;seen=true;const auto* tiff=bytes.data()+offset+8;
            const bool little=tiff[0]=='I'&&tiff[1]=='I',big=tiff[0]=='M'&&tiff[1]=='M';
            if((!little&&!big)||TiffShort(tiff+2,little)!=42)return 0;
            const size_t directory=TiffLong(tiff+4,little);if(directory>length-2)return 0;
            const size_t count=TiffShort(tiff+directory,little);if(count>(length-directory-2)/12)return 0;
            for(size_t index=0;index<count;++index){const auto* entry=tiff+directory+2+index*12;if(TiffShort(entry,little)==274){if(TiffShort(entry+2,little)!=3||TiffLong(entry+4,little)!=1)return 0;orientation=TiffShort(entry+8,little);}}
        }
        offset+=static_cast<size_t>(length)+12;
    }
    return orientation;
}
/// Decodes bounded PNG/JPEG through a lazy WIC pipeline, honoring ICC, EXIF orientation and straight RGBA8.
ImageDecodeResult Decode(const std::vector<uint8_t>& bytes,int maximumDimension,int maximumPixels,const ImageDecodeRequest& request) {
    if(request.IsCanceled()) return {};
    ComPtr<IWICImagingFactory> factory;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))) return Failure("WIC imaging factory is unavailable.");
    ComPtr<IWICStream> stream;
    if(FAILED(factory->CreateStream(&stream))||FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),static_cast<DWORD>(bytes.size())))) return Failure("WIC could not borrow the bounded encoded image.");
    ComPtr<IWICBitmapDecoder> decoder;
    if(FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder))) return Failure("WIC could not identify the encoded image.");
    GUID format{};UINT frames=0;
    if(FAILED(decoder->GetContainerFormat(&format))||FAILED(decoder->GetFrameCount(&frames))||frames!=1) return Failure("Encoded image is incomplete or contains multiple frames.");
    const bool png=IsEqualGUID(format,GUID_ContainerFormatPng),jpeg=IsEqualGUID(format,GUID_ContainerFormatJpeg);
    if(!png&&!jpeg) return Failure("Only PNG and JPEG image decoding is supported.");
    if((png&&!CompletePng(bytes))||(jpeg&&(bytes.size()<4||bytes[0]!=0xff||bytes[1]!=0xd8||bytes[bytes.size()-2]!=0xff||bytes.back()!=0xd9))) return Failure("Encoded image is incomplete or contains multiple frames.");
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width=0,height=0;
    if(FAILED(decoder->GetFrame(0,&frame))||FAILED(frame->GetSize(&width,&height))||!width||!height||width>16384||height>16384||uint64_t(width)*height>64000000) return Failure("Declared source exceeds the 16384-axis / 64000000-pixel native decode limit.");
    unsigned orientation=png?PngOrientation(bytes):1;
    ComPtr<IWICMetadataQueryReader> metadata;
    if(jpeg&&SUCCEEDED(frame->GetMetadataQueryReader(&metadata))) {
        PROPVARIANT value;PropVariantInit(&value);
        const HRESULT status=metadata->GetMetadataByName(jpeg?L"/app1/ifd/{ushort=274}":L"/eXIf/ifd/{ushort=274}",&value);
        if(SUCCEEDED(status)) {if(value.vt!=VT_UI2) {PropVariantClear(&value);return Failure("EXIF orientation must be an unsigned short.");}orientation=value.uiVal;}
        PropVariantClear(&value);
    }
    if(orientation<1||orientation>8) return Failure("Encoded image has an invalid EXIF orientation.");
    const double scale=std::min({1.0,double(maximumDimension)/std::max(width,height),std::sqrt(double(maximumPixels)/(double(width)*height))});
    UINT outputWidth=std::max(1u,static_cast<UINT>(std::floor(width*scale))),outputHeight=std::max(1u,static_cast<UINT>(std::floor(height*scale)));
    while(uint64_t(outputWidth)*outputHeight>static_cast<uint64_t>(maximumPixels)) {if(outputWidth>=outputHeight&&outputWidth>1)--outputWidth;else if(outputHeight>1)--outputHeight;else return Failure("Image cannot satisfy its pixel bound.");}
    ComPtr<IWICBitmapSource> source=frame;
    UINT contexts=0;
    const HRESULT contextsStatus=frame->GetColorContexts(0,nullptr,&contexts);
    if(FAILED(contextsStatus)&&contextsStatus!=WINCODEC_ERR_UNSUPPORTEDOPERATION)return Failure("WIC could not inspect embedded image color contexts.");
    ComPtr<IWICColorContext> srgb;
    ComPtr<IWICColorTransform> color;
    std::vector<ComPtr<IWICColorContext>> embedded;
    if(SUCCEEDED(contextsStatus)&&contexts) {
        if(contexts>8)return Failure("Image contains too many embedded color contexts.");
        embedded.resize(contexts);std::vector<IWICColorContext*> pointers(contexts);
        for(UINT i=0;i<contexts;++i){if(FAILED(factory->CreateColorContext(&embedded[i])))return Failure("WIC could not allocate image color contexts.");pointers[i]=embedded[i].Get();}
        UINT actual=0;if(FAILED(frame->GetColorContexts(contexts,pointers.data(),&actual))||actual!=contexts)return Failure("WIC could not read embedded color contexts.");
        IWICColorContext* selected=nullptr;
        for(const auto& context:embedded){WICColorContextType type{};if(FAILED(context->GetType(&type)))return Failure("WIC could not identify an embedded color context.");if(type==WICColorContextProfile){selected=context.Get();break;}if(type==WICColorContextExifColorSpace&&!selected)selected=context.Get();}
        if(selected){if(FAILED(factory->CreateColorContext(&srgb))||FAILED(srgb->InitializeFromExifColorSpace(1))||FAILED(factory->CreateColorTransformer(&color))||FAILED(color->Initialize(source.Get(),selected,srgb.Get(),GUID_WICPixelFormat32bppRGBA)))return Failure("WIC could not convert the embedded profile to sRGB.");source=color;}
    }
    ComPtr<IWICBitmapScaler> scaler;
    if(outputWidth!=width||outputHeight!=height) {
        if(FAILED(factory->CreateBitmapScaler(&scaler))||FAILED(scaler->Initialize(source.Get(),outputWidth,outputHeight,WICBitmapInterpolationModeFant))) return Failure("WIC could not create a bounded thumbnail.");
        source=scaler;
    }
    ComPtr<IWICBitmapFlipRotator> rotated;
    const WICBitmapTransformOptions transforms[]={WICBitmapTransformRotate0,WICBitmapTransformFlipHorizontal,WICBitmapTransformRotate180,WICBitmapTransformFlipVertical,static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270|WICBitmapTransformFlipHorizontal),WICBitmapTransformRotate90,static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90|WICBitmapTransformFlipHorizontal),WICBitmapTransformRotate270};
    if(orientation!=1) {
        if(FAILED(factory->CreateBitmapFlipRotator(&rotated))||FAILED(rotated->Initialize(source.Get(),transforms[orientation-1]))) return Failure("WIC could not apply EXIF orientation.");
        source=rotated;
    }
    ComPtr<IWICFormatConverter> converter;
    if(FAILED(factory->CreateFormatConverter(&converter))||FAILED(converter->Initialize(source.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return Failure("WIC could not convert the thumbnail to straight RGBA8.");
    UINT finalWidth=0,finalHeight=0;
    if(FAILED(converter->GetSize(&finalWidth,&finalHeight))||!finalWidth||!finalHeight||finalWidth>static_cast<UINT>(maximumDimension)||finalHeight>static_cast<UINT>(maximumDimension)||uint64_t(finalWidth)*finalHeight>static_cast<uint64_t>(maximumPixels)) return Failure("WIC thumbnail exceeds the requested dimension or pixel bound.");
    if(request.IsCanceled()) return {};
    ImageDecodeResult result;result.Width=finalWidth;result.Height=finalHeight;result.Pixels.resize(size_t(finalWidth)*finalHeight*4);
    if(FAILED(converter->CopyPixels(nullptr,finalWidth*4,static_cast<UINT>(result.Pixels.size()),result.Pixels.data()))) return Failure("WIC could not decode a complete thumbnail.");
    if(request.IsCanceled()) return {};
    for(size_t i=0;i<result.Pixels.size();i+=4) if(!result.Pixels[i+3]) result.Pixels[i]=result.Pixels[i+1]=result.Pixels[i+2]=0;
    return result;
}
}
/// <summary>Holds one serial job and a copied payload until its background decode finishes or is skipped.</summary>
struct ImageDecodeWorker::State final {
    /// <summary>Owns one bounded copied payload and its independently cancelable completion.</summary>
    struct Job final { std::shared_ptr<ImageDecodeRequest> Request; std::vector<uint8_t> Bytes; int Dimension,Pixels; };
    /// <summary>Serializes enqueue/shutdown only, never WIC work.</summary>
    std::mutex Mutex;
    /// <summary>Wakes the detached worker for enqueued work or shutdown.</summary>
    std::condition_variable Changed;
    /// <summary>Retains at most eight queued/running/completed operations through shared quota.</summary>
    std::shared_ptr<ImageDecodeRequest::Quota> Budget=std::make_shared<ImageDecodeRequest::Quota>();
    /// <summary>Owns pending payload copies, consumed by the single worker.</summary>
    std::deque<Job> Queue;
    /// <summary>Tracks outstanding caller-held requests for backend-shutdown cancellation.</summary>
    std::vector<std::weak_ptr<ImageDecodeRequest>> Requests;
    /// <summary>Stops acceptance and exits the worker after queued cancellations are released.</summary>
    bool Stopping=false;
    /// <summary>Pauses only the worker for deterministic tests; empty in production.</summary>
    std::function<void()> BeforeDecode;
};

ImageDecodeRequest::~ImageDecodeRequest() { if(Budget) { Budget->Bytes.fetch_sub(ReservedBytes); Budget->Count.fetch_sub(1); } }
void ImageDecodeRequest::Cancel() noexcept { Canceled.store(true,std::memory_order_release); std::lock_guard lock(Mutex); Value=ImageDecodeResult(); }
ImageDecodeResult ImageDecodeRequest::TakeResult() { if(!IsReady()) throw std::logic_error("Image decode request is incomplete."); std::lock_guard lock(Mutex); return IsCanceled()?ImageDecodeResult():std::move(Value); }
void ImageDecodeRequest::Publish(ImageDecodeResult result) { {std::lock_guard lock(Mutex); if(!IsCanceled()) Value=std::move(result);} Ready.store(true,std::memory_order_release); }
ImageDecodeWorker::ImageDecodeWorker():ImageDecodeWorker(std::function<void()>()) {}
ImageDecodeWorker::ImageDecodeWorker(std::function<void()> beforeDecode):Shared(std::make_shared<State>()) { Shared->BeforeDecode=std::move(beforeDecode); std::thread(&ImageDecodeWorker::Run,Shared).detach(); }
ImageDecodeWorker::~ImageDecodeWorker() {
    {std::lock_guard lock(Shared->Mutex); Shared->Stopping=true; for(const auto& weak:Shared->Requests) if(auto request=weak.lock()) request->Cancel();}
    Shared->Changed.notify_one();
}
std::shared_ptr<ImageDecodeRequest> ImageDecodeWorker::Begin(const uint8_t* bytes,size_t length,int dimension,int pixels) {
    auto request=std::shared_ptr<ImageDecodeRequest>(new ImageDecodeRequest());
    if(!bytes||!length||length>16*1024*1024||dimension<1||dimension>4096||pixels<1||pixels>16*1024*1024) { request->Publish(Failure("Image request violates the encoded-byte, dimension or pixel limits.")); return request; }
    std::lock_guard lock(Shared->Mutex);
    // Three RGBA buffers cover WIC thumbnail, native bitmap and generated-array handoff.
    // This reservation is a service-owned buffer bound, not a promise about WIC internal peak RSS.
    const size_t reservation=length+std::min(static_cast<size_t>(pixels),static_cast<size_t>(dimension)*dimension)*12;
    if(Shared->Stopping) {request->Cancel();request->Publish({});return request;}
    if(Shared->Budget->Count.load()>=8||Shared->Budget->Bytes.load()+reservation>256*1024*1024) { request->Publish(Failure("Image decoder queue or retained-buffer budget is full (8 requests / 256 MiB).")); return request; }
    try {
        std::vector<uint8_t> copy(bytes,bytes+length);
        Shared->Requests.erase(std::remove_if(Shared->Requests.begin(),Shared->Requests.end(),[](const auto& value){return value.expired();}),Shared->Requests.end());
        Shared->Requests.emplace_back(request);
        Shared->Queue.push_back({request,std::move(copy),dimension,pixels});
        request->Budget=Shared->Budget; request->ReservedBytes=reservation; Shared->Budget->Count.fetch_add(1); Shared->Budget->Bytes.fetch_add(reservation);
    } catch(const std::exception& error) {request->Publish(Failure(error.what()));return request;}
    Shared->Changed.notify_one(); return request;
}
void ImageDecodeWorker::Run(std::shared_ptr<State> state) {
    WindowsComApartment apartment;
    for(;;) {
        State::Job job;
        {std::unique_lock lock(state->Mutex); state->Changed.wait(lock,[&]{return state->Stopping||!state->Queue.empty();}); if(state->Queue.empty()) return; job=std::move(state->Queue.front());state->Queue.pop_front();}
        {
            ImageDecodeResult result;
            try {if(!job.Request->IsCanceled()) {if(state->BeforeDecode) state->BeforeDecode(); result=apartment.Failed()?Failure("Could not initialize the WIC worker COM apartment."):Decode(job.Bytes,job.Dimension,job.Pixels,*job.Request);}}
            catch(const std::exception& error) {result=Failure(error.what());}
            job.Request->Publish(std::move(result));
        }
    }
}
}
