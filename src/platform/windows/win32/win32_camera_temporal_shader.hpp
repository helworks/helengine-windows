#pragma once
#include "platform/windows/directx11/directx11_output_color_shader.hpp"
#include <string>
namespace helengine::windows {
    /// <summary>Rasterizes real previous vertices and resolves scene-linear temporal output before native geometry.</summary>
    inline const std::string CameraTemporalShader=std::string(DirectX11OutputColorShader)+R"(
cbuffer Temporal : register(b7) {
    float4x4 CurrentClip; float4x4 PreviousClip;
    float4 RenderSize; float4 Presentation;
};
Texture2D<float4> Reconstructed : register(t31);
Texture2D<float> SceneDepth : register(t32);
Texture2D<float2> DebugMotionVectors : register(t33);
Texture2D<float4> Diffuse : register(t0);
cbuffer MotionMaterial : register(b3) { float4 MotionBaseColor; };
SamplerState TemporalSampler : register(s10);
SamplerState DiffuseSampler : register(s0);
struct MotionInput {float3 Position:POSITION;float3 PreviousPosition:PREVIOUSPOSITION;float2 Uv:TEXCOORD0;};
struct MotionVertex {float4 Position:SV_POSITION;float4 Current:TEXCOORD0;float4 Previous:TEXCOORD1;float2 Uv:TEXCOORD2;};
MotionVertex MotionVS(MotionInput input) {
    MotionVertex output;
    output.Current=mul(float4(input.Position,1),CurrentClip);
    output.Previous=mul(float4(input.PreviousPosition,1),PreviousClip);
    output.Position=output.Current;
    output.Position.xy+=float2(2,-2)*RenderSize.zw/RenderSize.xy*output.Position.w;
    output.Uv=input.Uv;
    return output;
}
float2 MotionPS(MotionVertex input):SV_Target {
    // The color pass has already bound the material's diffuse map; transparent texels cannot own motion/depth.
    clip(Diffuse.Sample(DiffuseSampler,input.Uv).a*MotionBaseColor.a-0.001);
    float2 current=input.Current.xy/input.Current.w;
    float2 previous=input.Previous.xy/input.Previous.w;
    return (previous-current)*float2(0.5,-0.5);
}
float4 FullscreenVS(uint id:SV_VertexID):SV_POSITION {
    float2 points[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};
    return float4(points[id],0,1);
}
float NativeDepthPS(float4 position:SV_POSITION):SV_Depth {
    float2 uv=position.xy/Presentation.xy+RenderSize.zw/RenderSize.xy;
    int2 pixel=clamp(int2(uv*RenderSize.xy),int2(0,0),int2(RenderSize.xy)-1);
    return SceneDepth.Load(int3(pixel,0));
}
float4 PresentPS(float4 position:SV_POSITION):SV_Target {
    float2 uv=(position.xy-Presentation.zw)/RenderSize.xy;
    if(Presentation.x < -1) {
        int2 pixel=clamp(int2(uv*RenderSize.zw),int2(0,0),int2(RenderSize.zw)-1);
        float2 motion=DebugMotionVectors.Load(int3(pixel,0))*RenderSize.xy;
        float speed=length(motion);
        float hue=frac(atan2(motion.y,motion.x)/6.2831853+1);
        float3 wheel=saturate(abs(frac(hue+float3(0,2.0/3.0,1.0/3.0))*6-3)-1);
        return float4(wheel*saturate(speed/4),1);
    }
    float4 color=Reconstructed.SampleLevel(TemporalSampler,uv,0);
    float alpha=saturate(color.a);
    float3 radiance=alpha>0 ? max(color.rgb/alpha,0) : 0;
    if(Presentation.x>0.5) radiance=OutputSceneScRgb(radiance*Presentation.y);
    else if(Presentation.y<0) radiance=saturate(radiance);
    else {
        radiance=OutputSceneSdr(radiance*Presentation.y);

    }
    return float4(radiance*alpha,alpha);
}
)";
}
