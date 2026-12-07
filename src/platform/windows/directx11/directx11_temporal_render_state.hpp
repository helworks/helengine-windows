#pragma once
#include <array>
#include <cstdint>
#include <unordered_map>
#include "platform/windows/directx11/directx11_dlss.hpp"
#include "platform/windows/directx11/directx11_dynamic_resolution.hpp"
#include "platform/windows/directx11/directx11_dynamic_mode_policy.hpp"
#include "platform/windows/directx11/directx11_gpu_frame_timer.hpp"

namespace helengine::windows {
    /// Owns the one-device reconstruction runtime, shared frame clock and GPU-budget controller across output windows.
    class DirectX11TemporalRenderState {
    public:
        /// Initializes the optional SDK before any device or swapchain is created.
        DirectX11TemporalRenderState();
        /// Binds capability checks and asynchronous timestamps to the primary device.
        void AttachDevice(ID3D11Device* device, ID3D11DeviceContext* context);
        /// Applies validated shared policy without resetting histories for unchanged settings.
        void Configure(int mode, bool dynamicResolution, double budgetMilliseconds);
        /// Starts one logical frame and consumes completed GPU durations without waiting.
        void BeginFrame();
        /// Starts GPU timing for one output, excluding preceding presentation waits.
        void BeginSegment();
        /// Ends one output's GPU timing before its presentation.
        void EndSegment();
        /// Closes the shared query interval after all output segments.
        void EndFrame();
        /// Intersects live cameras' SDK bounds and starts at the most conservative optimal ratio.
        void RegisterBounds(uint32_t camera, double minimum, double maximum, double optimal);
        /// Removes a camera's bound contribution before its identity is released.
        void RemoveBounds(uint32_t camera);
        /// Exposes the shared optional SDK without transferring ownership.
        DirectX11Dlss& GetDlss();
        /// Returns the monotonically advancing token index shared by all cameras in one frame.
        uint32_t GetFrameIndex() const;
        /// Returns the effective reconstruction mode, including the automatic low-resolution override.
        int GetMode() const;
        /// Returns the current ratio, or the SDK optimal ratio when dynamic control is disabled.
        double GetScale() const;
        /// Returns smoothed valid GPU timestamp duration, or zero before the first measurement.
        double GetGpuMilliseconds() const;
        /// Returns the latest completed unsmoothed timestamp sample for host pacing.
        double GetLatestGpuMilliseconds() const { return LatestGpuMilliseconds; }
    private:
        /// Recomputes the legal intersection only after actual camera bounds change.
        void RecomputeBounds();
        /// Owns SDK resources and must be destroyed while the bootstrap's device still exists.
        DirectX11Dlss Dlss;
        /// Controls a common frame scale from completed GPU durations.
        DirectX11DynamicResolution Controller;
        /// Bridges the SDK's normal dynamic interval and fixed Ultra Performance tier.
        DirectX11DynamicModePolicy ModePolicy;
        /// Retains the normal SDK floor to project recovery cost from the lower tier.
        double NormalMinimumScale=0.5;
        /// Starts a tier transition at its legal minimum instead of jumping to the normal optimum.
        bool StartAtMinimum=false;
        /// Owns nonblocking timestamp queries and the immediate context reference.
        DirectX11GpuFrameTimer Timer;
        /// Retains minimum, maximum and optimal ratios for each registered live camera.
        std::unordered_map<uint32_t,std::array<double,3>> Bounds;
        /// Stores the requested reconstruction mode; zero retains the original renderer.
        int Mode = 0;
        /// Enables adaptation without changing the output monitor resolution.
        bool Dynamic = true;
        /// Stores the GPU budget shared by all camera outputs.
        double Budget = 1000.0/120.0;
        /// Stores measured rendering time independently of whether dynamic adaptation is enabled.
        double GpuMilliseconds = 0;
        /// Retains the latest valid sample independently of display smoothing.
        double LatestGpuMilliseconds = 0;
        /// Stores the SDK optimal ratio used while adaptation is disabled.
        double Optimal = 1.0;
        /// Tracks the current engine frame independently from individual swapchain Presents.
        uint32_t FrameIndex = 0;
        /// Pairs GPU frame and segment calls independently of reconstruction availability.
        bool TimingFrame = false;
        /// Distinguishes the first legal camera range from later range updates.
        bool HasBounds = false;
    };
}
