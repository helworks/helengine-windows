#include "platform/windows/painting/win32_paint_gpu.hpp"
#include "platform/windows/painting/win32_paint_shader_source.hpp"
#include <stdexcept>
#include <algorithm>

namespace helengine::windows {
void Win32PaintGpu::Check(HRESULT result,const char* operation) {
    if(FAILED(result)) throw std::runtime_error(std::string(operation)+" HRESULT="+std::to_string(static_cast<unsigned long>(result)));
}
Win32PaintGpu::Win32PaintGpu(ID3D11Device* device,ID3D11DeviceContext* context):Device(device),Context(context) {
    if(!device||!context||context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE) throw std::invalid_argument("Painting requires the host's immediate D3D11 device/context");
    Microsoft::WRL::ComPtr<ID3D11Device> owner; context->GetDevice(&owner);
    if(owner.Get()!=device) throw std::invalid_argument("Painting context must belong to the host device");
    constexpr UINT flags=D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3;
    Compilation=std::make_unique<DirectX11ShaderCompilation>(std::vector<DirectX11ShaderRequest>{
        {Win32PaintStampSource,"helengine.painting.stamp","PaintVertex","vs_5_0",flags,{}},
        {Win32PaintStampSource,"helengine.painting.stamp","PaintFragment","ps_5_0",flags,{}},
        {Win32PaintFaceSource,"helengine.painting.face","PaintFaceVertex","vs_5_0",flags,{}},
        {Win32PaintFaceSource,"helengine.painting.face","PaintFaceFragment","ps_5_0",flags,{}}});
}
bool Win32PaintGpu::IsReady() {
    if(Ready) return true;
    if(!Compilation->TryGetBytecodes(Bytecodes)) return false;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel;
    Microsoft::WRL::ComPtr<ID3D11BlendState> paint,erase;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depth;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster;
    Check(Device->CreateVertexShader(Bytecodes[0]->GetBufferPointer(),Bytecodes[0]->GetBufferSize(),nullptr,&vertex),"Create painting vertex shader");
    Check(Device->CreatePixelShader(Bytecodes[1]->GetBufferPointer(),Bytecodes[1]->GetBufferSize(),nullptr,&pixel),"Create painting pixel shader");
    D3D11_BLEND_DESC blend{}; auto& output=blend.RenderTarget[0];
    output.BlendEnable=TRUE; output.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    output.SrcBlend=output.SrcBlendAlpha=D3D11_BLEND_ONE;
    output.DestBlend=output.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
    output.BlendOp=output.BlendOpAlpha=D3D11_BLEND_OP_ADD;
    Check(Device->CreateBlendState(&blend,&paint),"Create painting source-over blend");
    output.SrcBlend=output.SrcBlendAlpha=D3D11_BLEND_ZERO;
    Check(Device->CreateBlendState(&blend,&erase),"Create painting destination-out blend");
    D3D11_DEPTH_STENCIL_DESC ds{}; ds.DepthFunc=D3D11_COMPARISON_ALWAYS;
    Check(Device->CreateDepthStencilState(&ds,&depth),"Create painting depth state");
    D3D11_RASTERIZER_DESC rs{}; rs.FillMode=D3D11_FILL_SOLID; rs.CullMode=D3D11_CULL_NONE; rs.DepthClipEnable=TRUE;
    Check(Device->CreateRasterizerState(&rs,&raster),"Create painting rasterizer");
    Vertex=std::move(vertex); Pixel=std::move(pixel); PaintBlend=std::move(paint); EraseBlend=std::move(erase); Depth=std::move(depth); Rasterizer=std::move(raster);
    Ready=true; Compilation.reset(); return true;
}
void Win32PaintGpu::Collect() {
    const HRESULT removed=Device->GetDeviceRemovedReason();
    for(auto it=Submissions.begin();it!=Submissions.end();) {
        auto& value=it->second;
        if(value.Status==PaintSubmissionStatus::Pending&&value.Submitted) {
            const HRESULT result=FAILED(removed)?removed:Context->GetData(value.Query.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if(FAILED(result)) {value.Status=PaintSubmissionStatus::Failed; value.Failure=result;}
            else if(result==S_OK) value.Status=PaintSubmissionStatus::Completed;
            if(value.Status!=PaintSubmissionStatus::Pending) {
                value.Buffers.clear(); value.Query.Reset(); value.UploadBytes=0;
                if(!value.Snapshot) value.Texture.Reset();
            }
        }
        if(value.Released&&value.Status!=PaintSubmissionStatus::Pending) it=Submissions.erase(it); else ++it;
    }
}
bool Win32PaintGpu::HasCapacity() {
    Collect(); Check(Device->GetDeviceRemovedReason(),"Painting device removed");
    return std::count_if(Submissions.begin(),Submissions.end(),[](const auto& item){return item.second.Status==PaintSubmissionStatus::Pending;})<8;
}
int64_t Win32PaintGpu::Begin(ID3D11Texture2D* texture,bool snapshot,std::vector<Microsoft::WRL::ComPtr<ID3D11Buffer>> buffers,int64_t bytes,ID3D11ShaderResourceView* view) {
    if(!HasCapacity()) return 0;
    if(NextHandle==INT64_MAX) throw std::overflow_error("Painting submission identity exhausted");
    Submission value; value.Texture=texture; value.View=view; value.Buffers=std::move(buffers); value.UploadBytes=bytes; value.Snapshot=snapshot;
    D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0}; Check(Device->CreateQuery(&query,&value.Query),"Create painting completion query");
    if(snapshot) Check(Device->CreateQuery(&query,&value.RetirementQuery),"Create painting frame retirement query");
    const auto handle=NextHandle++; Submissions.emplace(handle,std::move(value)); return handle;
}
void Win32PaintGpu::End(int64_t handle) {
    auto& value=Submissions.at(handle);
    if(value.Submitted) throw std::logic_error("Painting submission was already ended");
    Context->End(value.Query.Get()); value.Submitted=true; Context->Flush();
}
PaintSubmissionStatus Win32PaintGpu::Status(int64_t handle,bool snapshot) {
    Collect(); auto item=Submissions.find(handle);
    if(item==Submissions.end()||item->second.Released||item->second.Snapshot!=snapshot) throw std::invalid_argument("Unknown painting GPU handle");
    return item->second.Status;
}
HRESULT Win32PaintGpu::Failure(int64_t handle) {
    auto item=Submissions.find(handle);
    if(item==Submissions.end()||item->second.Released) throw std::invalid_argument("Unknown painting failure handle");
    return item->second.Failure;
}
void Win32PaintGpu::Release(int64_t handle,bool snapshot) {
    auto item=Submissions.find(handle);
    if(item==Submissions.end()||item->second.Released||item->second.Snapshot!=snapshot) throw std::invalid_argument("Unknown painting GPU handle release");
    item->second.Released=true; Collect();
}
void Win32PaintGpu::RetireSnapshot(int64_t handle,int64_t bytes) {
    auto item=Submissions.find(handle);
    if(item==Submissions.end()||item->second.Released||!item->second.Snapshot) throw std::invalid_argument("Unknown painting snapshot retirement");
    auto& value=item->second; value.Query=std::move(value.RetirementQuery); value.Status=PaintSubmissionStatus::Pending;
    value.FrameRetainedBytes=bytes; value.Released=true; Context->End(value.Query.Get()); Context->Flush(); Collect();
}
int64_t Win32PaintGpu::FrameRetainedSnapshotBytes() {
    Collect(); int64_t bytes=0;
    for(const auto& item:Submissions) if(item.second.Released&&item.second.Status==PaintSubmissionStatus::Pending) bytes+=item.second.FrameRetainedBytes;
    return bytes;
}
ID3D11Texture2D* Win32PaintGpu::SnapshotTexture(int64_t handle) {
    if(Status(handle,true)!=PaintSubmissionStatus::Completed) throw std::logic_error("Painting snapshot is not ready");
    return Submissions.at(handle).Texture.Get();
}
int64_t Win32PaintGpu::UploadBytes(int64_t handle) { Collect(); auto item=Submissions.find(handle); return item==Submissions.end()?0:item->second.UploadBytes; }
}
