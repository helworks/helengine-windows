#include "platform/windows/directx11/directx11_temporal_render_state.hpp"
#include <iostream>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace helengine::windows {
    DirectX11TemporalRenderState::DirectX11TemporalRenderState() { Dlss.InitializeBeforeDevice(); }
    void DirectX11TemporalRenderState::AttachDevice(ID3D11Device* device, ID3D11DeviceContext* context) {
        Timer.Initialize(device,context);
        Dlss.AttachDevice(device);
    }
    void DirectX11TemporalRenderState::Configure(int mode,bool dynamicResolution,double budgetMilliseconds) {
        if(mode<0 || mode>5 || !std::isfinite(budgetMilliseconds) || budgetMilliseconds<1 || budgetMilliseconds>100)
            throw std::invalid_argument("DLSS requires mode 0..5 and GPU budget 1..100 milliseconds.");
        if(Mode!=mode || Dynamic!=dynamicResolution) Timer.DiscardPendingSamples();
        if(Mode!=mode || Dynamic!=dynamicResolution) {
            ModePolicy.Reset();StartAtMinimum=false;
            Bounds.clear();HasBounds=false;Optimal=1;GpuMilliseconds=0;LatestGpuMilliseconds=0;
            Controller=DirectX11DynamicResolution();
        }
        Mode=mode;Dynamic=dynamicResolution;Budget=budgetMilliseconds;
        Controller.SetBudgetMilliseconds(Budget);
    }
    void DirectX11TemporalRenderState::BeginFrame() {
        if(TimingFrame) throw std::logic_error("Shared GPU frame was not closed.");
        ++FrameIndex;
        const bool upscaling=Mode!=0 && Dlss.IsAvailable();
        double milliseconds=0;
        if(Timer.TryGetMilliseconds(milliseconds)) {
            LatestGpuMilliseconds=milliseconds;
            GpuMilliseconds=GpuMilliseconds==0 ? milliseconds : GpuMilliseconds+(milliseconds-GpuMilliseconds)*0.2;
            if(upscaling && Dynamic && HasBounds && Controller.ObserveGpuMilliseconds(milliseconds)) {
                std::clog << ("dlss.dynamic gpu_ms="+std::to_string(milliseconds)
                    +" scale="+std::to_string(Controller.Scale())+" saturated="+std::to_string(Controller.BudgetSaturated())) << std::endl;
            }
        }
        if(upscaling && Dynamic && HasBounds && Mode>=1 && Mode<=3 && milliseconds>0
            && ModePolicy.Observe(GpuMilliseconds,Budget,Controller.BudgetSaturated(),Controller.Scale(),NormalMinimumScale)) {
            Timer.DiscardPendingSamples();Bounds.clear();HasBounds=false;Optimal=1;StartAtMinimum=true;
            Controller=DirectX11DynamicResolution();Controller.SetBudgetMilliseconds(Budget);
            GpuMilliseconds=0;LatestGpuMilliseconds=0;
        }
        if(upscaling) Dlss.BeginFrame(FrameIndex);
        Timer.BeginFrame();TimingFrame=true;
    }
    void DirectX11TemporalRenderState::BeginSegment() { if(TimingFrame) Timer.BeginSegment(); }
    void DirectX11TemporalRenderState::EndSegment() { if(TimingFrame) Timer.EndSegment(); }
    void DirectX11TemporalRenderState::EndFrame() { if(TimingFrame) {Timer.EndFrame();TimingFrame=false;} }
    void DirectX11TemporalRenderState::RegisterBounds(uint32_t camera,double minimum,double maximum,double optimal) {
        if(!std::isfinite(minimum)||!std::isfinite(maximum)||!std::isfinite(optimal)||minimum<=0||minimum>maximum||maximum>1||optimal<minimum||optimal>maximum)
            throw std::invalid_argument("DLSS camera returned invalid scale bounds.");
        const std::array<double,3> next{minimum,maximum,optimal};
        auto found=Bounds.find(camera);
        if(found!=Bounds.end()&&found->second==next) return;
        Timer.DiscardPendingSamples();Bounds[camera]=next;RecomputeBounds();
    }
    void DirectX11TemporalRenderState::RemoveBounds(uint32_t camera) { if(Bounds.erase(camera)) RecomputeBounds(); }
    void DirectX11TemporalRenderState::RecomputeBounds() {
        if(Bounds.empty()) {HasBounds=false;Optimal=1;return;}
        double minimum=0,maximum=1,optimal=1;
        for(const auto& entry:Bounds) {
            minimum=std::max(minimum,entry.second[0]);maximum=std::min(maximum,entry.second[1]);optimal=std::min(optimal,entry.second[2]);
        }
        if(minimum>maximum) throw std::runtime_error("DLSS camera scale ranges do not overlap.");
        Optimal=std::clamp(optimal,minimum,maximum);
        if(!ModePolicy.IsReduced()) NormalMinimumScale=minimum;
        if(!HasBounds) {
            DirectX11DynamicResolution::Settings settings;
            settings.GpuBudgetMilliseconds=Budget;settings.MinimumScale=minimum;settings.MaximumScale=maximum;settings.InitialScale=StartAtMinimum ? minimum : Optimal;
            Controller=DirectX11DynamicResolution(settings);HasBounds=true;StartAtMinimum=false;
        } else Controller.SetScaleBounds(minimum,maximum);
    }
    DirectX11Dlss& DirectX11TemporalRenderState::GetDlss() {return Dlss;}
    uint32_t DirectX11TemporalRenderState::GetFrameIndex() const {return FrameIndex;}
    int DirectX11TemporalRenderState::GetMode() const {return ModePolicy.IsReduced() ? 4 : Mode;}
    double DirectX11TemporalRenderState::GetGpuMilliseconds() const {return GpuMilliseconds;}
    double DirectX11TemporalRenderState::GetScale() const {return StartAtMinimum ? NormalMinimumScale : Dynamic ? Controller.Scale() : Optimal;}
}
