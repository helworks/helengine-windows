#include "platform/windows/directx11/directx11_dynamic_mode_policy.hpp"
#include "platform/windows/directx11/directx11_dynamic_resolution.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

#if defined(HELENGINE_TEST_GPU_TIMER)
#include "platform/windows/directx11/directx11_gpu_frame_timer.hpp"
#include <chrono>
#include <thread>
#endif

using helengine::windows::DirectX11DynamicResolution;

/// <summary>Fails a deterministic trace at the first violated behavior contract.</summary>
void Require(bool condition, const char* message) {
    if (!condition) { throw std::runtime_error(message); }
}

/// <summary>Feeds genuine controller observations without sleeping, a device, a window or CPU-frame duration.</summary>
void Feed(DirectX11DynamicResolution& controller, double milliseconds, unsigned samples) {
    for (unsigned index = 0; index < samples; ++index) { controller.ObserveGpuMilliseconds(milliseconds); }
}

/// <summary>Catches absent downscaling, floor violations, ineffective-pixel oscillation and missing saturation reporting.</summary>
void SustainedGpuPressureSettlesAtFloor() {
    DirectX11DynamicResolution controller;
    Feed(controller, 40.0, 500);
    Require(controller.Scale() == 0.25, "Sustained GPU pressure did not reach the legal floor.");
    Require(controller.BudgetSaturated(), "GPU pressure at the SDK floor was not reported.");
    Require(controller.PixelCostInsensitive(), "Constant GPU overhead was not distinguished from pixel-sensitive work.");
    for (unsigned index = 0; index < 500; ++index) {
        Require(!controller.ObserveGpuMilliseconds(40.0), "Over-budget floor oscillated or reallocated.");
    }
}

/// <summary>Catches CPU-time coupling, invalid-sample poisoning and invalid samples consuming cooldown.</summary>
void MissingAndInvalidGpuSamplesDoNotChangeScale() {
    DirectX11DynamicResolution controller;
    for (unsigned index = 0; index < 100; ++index) {
        Require(!controller.ObserveGpuMilliseconds(std::numeric_limits<double>::quiet_NaN()), "NaN changed scale.");
        controller.ObserveGpuMilliseconds(std::numeric_limits<double>::infinity());
        controller.ObserveGpuMilliseconds(-1.0);
        controller.ObserveGpuMilliseconds(0.0);
    }
    Require(controller.Scale() == 1.0 && controller.SmoothedGpuMilliseconds() == 0.0, "Absent GPU timing changed control state.");
    Feed(controller, 40.0, 2);
    const double reduced = controller.Scale();
    Require(reduced < 1.0, "Valid GPU samples were never accepted.");
    Feed(controller, std::numeric_limits<double>::quiet_NaN(), 100);
    Feed(controller, 40.0, 2);
    Require(controller.Scale() == reduced, "Invalid samples consumed the post-change cooldown.");
}

/// <summary>Catches missing hysteresis and unstable allocation near the budget.</summary>
void BudgetNoiseKeepsAllocationsStable() {
    DirectX11DynamicResolution controller;
    for (unsigned index = 0; index < 1000; ++index) {
        Require(!controller.ObserveGpuMilliseconds(index % 2 == 0 ? 16.0 : 17.3), "Deadband GPU noise changed internal resolution.");
    }
    Require(controller.Scale() == 1.0, "Stable input drifted from full resolution.");
}

/// <summary>Catches unrestricted upward jumps, missing recovery hysteresis and reallocation storms.</summary>
void RecoveryIsSlowerThanPressureAndRespectsCooldown() {
    DirectX11DynamicResolution::Settings settings;
    settings.InitialScale = 0.5;
    DirectX11DynamicResolution controller(settings);
    Feed(controller, 5.0, 29);
    Require(controller.Scale() == 0.5, "Recovery ignored sustained-headroom requirement.");
    controller.ObserveGpuMilliseconds(5.0);
    Require(controller.Scale() > 0.5 && controller.Scale() <= 0.53125, "Recovery made an unbounded upward jump.");
    const double recovered = controller.Scale();
    Feed(controller, 5.0, 8);
    Require(controller.Scale() == recovered, "Recovery reallocated again inside cooldown.");
    Feed(controller, 5.0, 1000);
    Require(controller.Scale() == 1.0 && !controller.BudgetSaturated(), "Headroom failed to recover the SDK maximum.");
}

/// <summary>Catches dropped SDK bounds, stale budget values and improper history resets.</summary>
void RuntimeBoundsAndBudgetPreserveValidHistory() {
    DirectX11DynamicResolution controller;
    Feed(controller, 12.0, 10);
    const double duration = controller.SmoothedGpuMilliseconds();
    controller.SetScaleBounds(0.375, 0.625);
    Require(controller.Scale() == 0.625, "Smaller SDK maximum was ignored.");
    controller.SetBudgetMilliseconds(8.33);
    Require(controller.SmoothedGpuMilliseconds() == duration, "Budget setter discarded measured GPU history.");
    for (unsigned index = 0; index < 300; ++index) {
        controller.SetScaleBounds(0.375, 0.625);
        controller.SetBudgetMilliseconds(8.33);
        controller.ObserveGpuMilliseconds(12.0);
    }
    Require(controller.Scale() == 0.375 && controller.BudgetSaturated(), "120-Hz budget or SDK minimum was ignored.");
    controller.SetBudgetMilliseconds(16.67);
    Feed(controller, 12.0, 1000);
    Require(controller.Scale() == 0.625, "Relaxed budget failed to recover within the smaller SDK interval.");
    controller.Reset();
    Require(controller.Scale() == 0.625 && controller.SmoothedGpuMilliseconds() == 0.0, "Reset failed to respect current bounds and discard timings.");
}

/// <summary>Catches false fixed-cost classification and continued reallocations after pixel-sensitive work reaches its budget interval.</summary>
void PixelSensitiveWorkConvergesWithoutOscillation() {
    DirectX11DynamicResolution controller;
    unsigned allocations = 0;
    for (unsigned index = 0; index < 1000; ++index) {
        const double scale = controller.Scale();
        const double gpuMilliseconds = 2.0 + 20.0 * scale * scale;
        if (controller.ObserveGpuMilliseconds(gpuMilliseconds)) { ++allocations; }
    }
    Require(controller.Scale() >= 0.75 && controller.Scale() < 1.0, "Pixel-sensitive work failed to retain useful image quality.");
    Require(controller.SmoothedGpuMilliseconds() < 18.1, "Pixel-sensitive work did not settle close to the GPU budget.");
    Require(!controller.PixelCostInsensitive() && !controller.BudgetSaturated(), "Improving pixel-sensitive work was reported as fixed GPU cost or saturation.");
    Require(allocations <= 12, "Steady pixel-sensitive workload caused continuing allocation oscillation.");
}

/// <summary>Catches missing per-camera SDK clamps, wrong rounding and invalid input silently entering control state.</summary>
void ExtentsAndInvalidConfigurationAreEnforced() {
    Require(DirectX11DynamicResolution::CalculateExtent(1920, 0.5, 640, 1280) == 960, "Internal dimension was not scaled.");
    Require(DirectX11DynamicResolution::CalculateExtent(1080, 0.25, 360, 720) == 360, "SDK minimum dimension was ignored.");
    Require(DirectX11DynamicResolution::CalculateExtent(1920, 1.0, 640, 1280) == 1280, "SDK maximum dimension was ignored.");
    Require(DirectX11DynamicResolution::CalculateExtent(101, 0.5, 1, 100) == 51, "Odd dimensions were not rounded to nearest pixel.");
    unsigned rejected = 0;
    try { DirectX11DynamicResolution::Settings settings; settings.GpuBudgetMilliseconds = 0; DirectX11DynamicResolution bad(settings); } catch (const std::invalid_argument&) { ++rejected; }
    try { DirectX11DynamicResolution::Settings settings; settings.MinimumScale = 0.8; settings.MaximumScale = 0.5; DirectX11DynamicResolution bad(settings); } catch (const std::invalid_argument&) { ++rejected; }
    try { DirectX11DynamicResolution controller; controller.SetBudgetMilliseconds(std::numeric_limits<double>::infinity()); } catch (const std::invalid_argument&) { ++rejected; }
    try { DirectX11DynamicResolution::CalculateExtent(1920, 0.5, 1000, 500); } catch (const std::invalid_argument&) { ++rejected; }
    Require(rejected == 4, "Invalid control configuration or SDK bounds were silently accepted.");
}

#if defined(HELENGINE_TEST_GPU_TIMER)
using helengine::windows::DirectX11GpuFrameTimer;

/// <summary>Completes fixture commands using a bounded, test-only event wait; production timing never waits or flushes.</summary>
void Complete(ID3D11Device* device, ID3D11DeviceContext* context) {
    Microsoft::WRL::ComPtr<ID3D11Query> completion;
    D3D11_QUERY_DESC description{}; description.Query = D3D11_QUERY_EVENT;
    Require(SUCCEEDED(device->CreateQuery(&description, completion.GetAddressOf())), "Cannot create fixture completion event.");
    context->End(completion.Get());
    context->Flush();
    for (unsigned attempt = 0; attempt < 500; ++attempt) {
        BOOL finished = FALSE;
        HRESULT result = context->GetData(completion.Get(), &finished, sizeof(finished), D3D11_ASYNC_GETDATA_DONOTFLUSH);
        Require(SUCCEEDED(result), "Fixture completion event failed.");
        if (result == S_OK && finished) { return; }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    throw std::runtime_error("Fixture GPU commands did not finish within the test deadline.");
}

/// <summary>Catches obsolete mode/range samples escaping invalidation or premature reuse of in-flight query slots.</summary>
void PendingGpuSamplesAreDiscardedWithoutReusingQueries() {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL level{};
    Require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
        device.GetAddressOf(), &level, context.GetAddressOf())), "Cannot create headless WARP fixture.");
    DirectX11GpuFrameTimer timer;
    timer.Initialize(device.Get(), context.Get());
    for (unsigned frame = 0; frame < 7; ++frame) {
        Require(timer.BeginFrame(), "Fresh query ring filled before seven frames.");
        timer.BeginSegment(); timer.EndSegment(); timer.EndFrame();
    }
    Require(timer.BeginFrame(), "Eighth frame could not begin.");
    timer.BeginSegment();
    timer.DiscardPendingSamples();
    timer.DiscardPendingSamples();
    timer.EndSegment();
    timer.BeginSegment(); timer.EndSegment(); timer.EndFrame();
    Require(!timer.BeginFrame(), "Discard prematurely reused an in-flight query slot.");
    timer.BeginSegment(); timer.EndSegment(); timer.EndFrame();
    Complete(device.Get(), context.Get());
    double milliseconds = -1.0;
    Require(!timer.TryGetMilliseconds(milliseconds) && milliseconds == -1.0,
        "Pending or actively recorded old-policy frame escaped invalidation.");
    Require(timer.BeginFrame(), "Completed invalid queries did not release ring ownership.");
    timer.BeginSegment(); timer.EndSegment(); timer.EndFrame();
    Complete(device.Get(), context.Get());
    Require(timer.TryGetMilliseconds(milliseconds) && milliseconds > 0.0,
        "Invalidation leaked into the next genuinely new-policy frame.");
    timer.DiscardPendingSamples();
    Require(timer.BeginFrame(), "Empty-ring invalidation damaged the timer.");
    timer.BeginSegment(); timer.EndSegment(); timer.EndFrame();
    Complete(device.Get(), context.Get());
    Require(timer.TryGetMilliseconds(milliseconds), "Empty-ring invalidation suppressed future valid frames.");
    std::cout << "PASS WARP discard: pending+active invalidated, repeated discard safe, in-flight ring ownership preserved, new-policy samples recover.\n";
}
#endif

/// <summary>Requires heavy over-budget rendering to halve linear resolution within six valid samples.</summary>
void SeverePressureDropsQuickly() {
    DirectX11DynamicResolution::Settings settings;
    settings.GpuBudgetMilliseconds=2.0;
    DirectX11DynamicResolution controller(settings);
    Feed(controller,8.0,2);
    Require(controller.Scale()<=0.75,"Severe pressure did not drop at least a quarter after two samples.");
    Feed(controller,8.0,4);
    Require(controller.Scale()<=0.5,"Severe pressure did not reach half scale within six samples.");
}
/// Proves floor escape, stable low-tier pressure and conservative recovery through the unsupported SDK gap.
void AutomaticModeCrossesSdkFloorWithoutOscillation() {
    helengine::windows::DirectX11DynamicModePolicy policy;
    for(int index=0;index<20;++index) policy.Observe(8,2,false,0.7,0.5);
    Require(!policy.IsReduced(),"Mode changed before normal resolution reached its floor.");
    for(int index=0;index<4;++index) policy.Observe(8,2,true,0.5,0.5);
    Require(policy.IsReduced(),"Over-budget SDK floor never selected the 720p tier.");
    for(int index=0;index<1000;++index) policy.Observe(3,2,true,1.0/3.0,0.5);
    Require(policy.IsReduced(),"Over-budget low tier oscillated back into higher resolution.");
    for(int index=0;index<119;++index) policy.Observe(0.5,2,false,1.0/3.0,0.5);
    Require(policy.IsReduced(),"Low tier recovered before sustained projected headroom.");
    policy.Observe(std::numeric_limits<double>::quiet_NaN(),2,false,1.0/3.0,0.5);
    Require(policy.IsReduced(),"Invalid GPU timing advanced mode recovery.");
    Require(policy.Observe(0.5,2,false,1.0/3.0,0.5) && !policy.IsReduced(),"Sustained projected headroom failed to restore normal range.");
    policy.Reset();Require(!policy.IsReduced(),"Explicit preference reset kept an adaptive mode override.");
}
/// <summary>Runs deterministic GPU-budget control traces independently of NVIDIA, the player and live rendering.</summary>
int main() {
    try {
        AutomaticModeCrossesSdkFloorWithoutOscillation();
        SeverePressureDropsQuickly();
        SustainedGpuPressureSettlesAtFloor();
        MissingAndInvalidGpuSamplesDoNotChangeScale();
        BudgetNoiseKeepsAllocationsStable();
        RecoveryIsSlowerThanPressureAndRespectsCooldown();
        RuntimeBoundsAndBudgetPreserveValidHistory();
        ExtentsAndInvalidConfigurationAreEnforced();
        PixelSensitiveWorkConvergesWithoutOscillation();
#if defined(HELENGINE_TEST_GPU_TIMER)
        PendingGpuSamplesAreDiscardedWithoutReusingQueries();
#endif
        std::cout << "PASS 9 dynamic-resolution traces: automatic 720p tier, aggressive reduction, pressure/floor, invalid GPU timings, deadband, slow recovery/cooldown, runtime SDK bounds/budget, extent validation, pixel-sensitive convergence.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
