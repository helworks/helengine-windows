#include "platform/windows/directx11/directx11_pipeline_trace.hpp"
#include "platform/windows/directx11/directx11_bootstrap.hpp"

#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace helengine::windows {
    DirectX11PipelineTrace::DirectX11PipelineTrace(DirectX11Bootstrap& output)
        : Context(output.GetDeviceContext()) {
        const D3D11_QUERY_DESC pipeline{D3D11_QUERY_PIPELINE_STATISTICS, 0};
        const D3D11_QUERY_DESC samples{D3D11_QUERY_OCCLUSION, 0};
        for (size_t index = 0; index < Capacity; ++index) {
            if (FAILED(output.GetDevice()->CreateQuery(&pipeline, Statistics[index].GetAddressOf())) ||
                FAILED(output.GetDevice()->CreateQuery(&samples, Occlusion[index].GetAddressOf()))) {
                throw std::runtime_error("D3D11 pipeline or occlusion queries unavailable.");
            }
        }
    }

    DirectX11PipelineTrace::~DirectX11PipelineTrace() {
        if (Active) {
            Context->End(Occlusion[Completed].Get());
            Context->End(Statistics[Completed].Get());
        }
    }

    void DirectX11PipelineTrace::Begin(const char* name) {
        if (Active || Completed == Capacity) { throw std::logic_error("Unexpected D3D11 trace interval."); }
        Names[Completed] = name;
        Context->Begin(Statistics[Completed].Get());
        Context->Begin(Occlusion[Completed].Get());
        Active = true;
    }

    void DirectX11PipelineTrace::End() {
        if (!Active) { throw std::logic_error("No D3D11 trace interval is open."); }
        Context->End(Occlusion[Completed].Get());
        Context->End(Statistics[Completed].Get());
        Active = false;
        Bindings[Completed] = DescribeBindings();
        ++Completed;
    }

    std::string DirectX11PipelineTrace::DescribeBindings() const {
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        Context->IAGetPrimitiveTopology(&topology);
        UINT stride = 0, offset = 0;
        Microsoft::WRL::ComPtr<ID3D11Buffer> vertices;
        Context->IAGetVertexBuffers(0, 1, vertices.GetAddressOf(), &stride, &offset);
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> color;
        Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;
        Context->OMGetRenderTargets(1, color.GetAddressOf(), depth.GetAddressOf());
        std::ostringstream result;
        result << std::setprecision(9) << "{\"topology\":" << topology << ",\"vertexStride0\":" << stride
               << ",\"vertexOffset0\":" << offset << ",\"colorFormat0\":";
        if (color) {
            D3D11_RENDER_TARGET_VIEW_DESC desc{};
            color->GetDesc(&desc);
            result << desc.Format;
        } else { result << "null"; }
        result << ",\"depthFormat\":";
        if (depth) {
            D3D11_DEPTH_STENCIL_VIEW_DESC desc{};
            depth->GetDesc(&desc);
            result << desc.Format;
        } else { result << "null"; }
        D3D11_VIEWPORT views[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
        UINT count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
        Context->RSGetViewports(&count, views);
        result << ",\"viewports\":[";
        for (UINT index = 0; index < count; ++index) {
            const auto& view = views[index];
            if (index) { result << ','; }
            result << '[' << view.TopLeftX << ',' << view.TopLeftY << ',' << view.Width << ',' << view.Height
                   << ',' << view.MinDepth << ',' << view.MaxDepth << ']';
        }
        result << "]}";
        return result.str();
    }

    void DirectX11PipelineTrace::Read(ID3D11Query* query, void* data, UINT bytes, ULONGLONG deadline) {
        for (;;) {
            const auto result = Context->GetData(query, data, bytes, D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (result == S_OK) { return; }
            if (result != S_FALSE) { throw std::runtime_error("D3D11 trace query readback failed."); }
            if (GetTickCount64() >= deadline) { throw std::runtime_error("D3D11 trace query timed out."); }
            Sleep(1);
        }
    }

    void DirectX11PipelineTrace::WriteJson(DirectX11Bootstrap& output, std::ostream& reply) {
        if (Active || Completed != Capacity) { throw std::logic_error("Incomplete D3D11 trace."); }
        const auto deadline = GetTickCount64() + 10000;
        Context->Flush();
        reply << "{\"api\":\"D3D11\",\"samples\":" << output.GetSampleCount()
              << ",\"dxgiFormat\":" << output.GetOutputFormat()
              << ",\"featureLevel\":" << output.GetDevice()->GetFeatureLevel() << ",\"regions\":[";
        for (size_t index = 0; index < Completed; ++index) {
            D3D11_QUERY_DATA_PIPELINE_STATISTICS stats{};
            UINT64 passed = 0;
            Read(Statistics[index].Get(), &stats, sizeof(stats), deadline);
            Read(Occlusion[index].Get(), &passed, sizeof(passed), deadline);
            if (index) { reply << ','; }
            reply << "{\"name\":\"" << Names[index] << "\",\"iaVertices\":" << stats.IAVertices
                  << ",\"iaPrimitives\":" << stats.IAPrimitives << ",\"vsInvocations\":" << stats.VSInvocations
                  << ",\"gsInvocations\":" << stats.GSInvocations << ",\"gsPrimitives\":" << stats.GSPrimitives
                  << ",\"clipInvocations\":" << stats.CInvocations << ",\"clipPrimitives\":" << stats.CPrimitives
                  << ",\"psInvocations\":" << stats.PSInvocations << ",\"hsInvocations\":" << stats.HSInvocations
                  << ",\"dsInvocations\":" << stats.DSInvocations << ",\"csInvocations\":" << stats.CSInvocations
                  << ",\"samplesPassed\":" << passed << ",\"endState\":" << Bindings[index] << '}';
        }
        reply << "]}";
    }
}
