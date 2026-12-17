#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <ostream>
#include <string>

namespace helengine::windows {
    class DirectX11Bootstrap;

    /// <summary>Owns a single paused-step capture of GPU counters from the immediate context.</summary>
    class DirectX11PipelineTrace {
        /// <summary>One pair of pipeline and sample queries per named region in RenderFrame.</summary>
        static constexpr size_t Capacity = 4;
        /// <summary>Borrowed context that receives the render commands between query markers.</summary>
        ID3D11DeviceContext* Context;
        /// <summary>GPU-measured input, shader and rasterizer work per region.</summary>
        std::array<Microsoft::WRL::ComPtr<ID3D11Query>, Capacity> Statistics;
        /// <summary>Samples surviving depth and stencil tests in each region.</summary>
        std::array<Microsoft::WRL::ComPtr<ID3D11Query>, Capacity> Occlusion;
        /// <summary>Static region names in submission order, independent of renderer implementation.</summary>
        std::array<const char*, Capacity> Names{};
        /// <summary>Context bindings sampled at each interval's end, independently of the asynchronous GPU results.</summary>
        std::array<std::string, Capacity> Bindings;
        /// <summary>Number of complete query pairs ready for readback.</summary>
        size_t Completed = 0;
        /// <summary>Tracks a live pair so exceptional exits still end both queries.</summary>
        bool Active = false;

        /// <summary>Read one completed query using the common deadline for the entire frame.</summary>
        void Read(ID3D11Query* query, void* data, UINT bytes, ULONGLONG deadline);
        /// <summary>Describe current assembler, render target and viewport state without changing any bindings.</summary>
        std::string DescribeBindings() const;

    public:
        /// <summary>Create all counters before the player consumes any input for this step.</summary>
        explicit DirectX11PipelineTrace(DirectX11Bootstrap& output);
        /// <summary>Close an outstanding interval when the renderer aborts its frame.</summary>
        ~DirectX11PipelineTrace();
        /// <summary>Mark the first command of a non-overlapping region named by a string literal.</summary>
        void Begin(const char* name);
        /// <summary>Mark the last command in the currently active region.</summary>
        void End();
        /// <summary>Flush once and report hardware results in submission order before the next step.</summary>
        void WriteJson(DirectX11Bootstrap& output, std::ostream& reply);
    };
}
