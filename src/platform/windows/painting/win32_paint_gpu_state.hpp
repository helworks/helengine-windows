#pragma once
#include "platform/windows/win32/win32_scene_ink_gpu_state.hpp"
namespace helengine::windows {
/// <summary>Restores normal scene bindings and programmable geometry stages around offscreen painting.</summary>
class Win32PaintGpuState final {
    /// <summary>Restores all render targets, sampled textures, constants, input, viewport and fixed state touched by painting.</summary>
    Win32SceneInkGpuState Scene;
    /// <summary>Borrows the render-thread immediate context.</summary>
    ID3D11DeviceContext* Context;
    /// <summary>Retains an optional caller geometry shader while painting uses vertex-only geometry.</summary>
    Microsoft::WRL::ComPtr<ID3D11GeometryShader> Geometry;
    /// <summary>Retains an optional caller hull shader.</summary>
    Microsoft::WRL::ComPtr<ID3D11HullShader> Hull;
    /// <summary>Retains an optional caller domain shader.</summary>
    Microsoft::WRL::ComPtr<ID3D11DomainShader> Domain;
public:
    /// <summary>Captures caller bindings before clearing stages that cannot participate in UV stamp draws.</summary>
    explicit Win32PaintGpuState(ID3D11DeviceContext* context):Scene(context),Context(context) {
        Context->GSGetShader(&Geometry,nullptr,nullptr); Context->HSGetShader(&Hull,nullptr,nullptr); Context->DSGetShader(&Domain,nullptr,nullptr);
        Context->GSSetShader(nullptr,nullptr,0); Context->HSSetShader(nullptr,nullptr,0); Context->DSSetShader(nullptr,nullptr,0);
    }
    /// <summary>Restores optional programmable stages before the contained normal state scope restores the remaining bindings.</summary>
    ~Win32PaintGpuState() { Context->GSSetShader(Geometry.Get(),nullptr,0); Context->HSSetShader(Hull.Get(),nullptr,0); Context->DSSetShader(Domain.Get(),nullptr,0); }
};
}
