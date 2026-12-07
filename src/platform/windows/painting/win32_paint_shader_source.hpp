#pragma once
#include "platform/windows/directx11/directx11_output_color_shader.hpp"
namespace helengine::windows {
/// <summary>Native copy of the generic HelEngine PaintStamp.hlsl contract, independent of app content.</summary>
inline constexpr const char* Win32PaintStampSource = R"HLSL(// 48-byte instance: legacy geometry/color plus version-two inward edge softness.
struct Stamp { float4 Geometry; float4 Color; float4 Options; };
cbuffer Instances : register(b0) { Stamp Stamps[1024]; };
cbuffer Canvas : register(b1) { float2 CanvasSize; float2 Padding; };
// Numeric face mask generated from bounded canvas-clipped triangles; no app geometry or brush algorithm lives here.
cbuffer FaceClip : register(b2) { float4 ClipMeta; float4 ClipPoints[930]; };
struct StampVertex { float4 Position : SV_Position; float2 UV : TEXCOORD0; float4 Color : COLOR0; float Blur : TEXCOORD1; float FillCanvas : TEXCOORD2; };
StampVertex PaintVertex(uint vertexID : SV_VertexID,uint instanceID : SV_InstanceID) {
    const float2 corners[6]={float2(-1,-1),float2(1,-1),float2(-1,1),float2(1,-1),float2(1,1),float2(-1,1)};
    Stamp stamp=Stamps[instanceID];
    float2 uv=corners[vertexID];
    float2 radius=max(stamp.Geometry.zw,float2(0.001,0.001));
    float2 expanded=radius+1;
    float2 pixel=stamp.Geometry.xy+uv*expanded;
    StampVertex result;
    result.Position=float4(pixel.x/CanvasSize.x*2-1,1-pixel.y/CanvasSize.y*2,0,1);
    result.UV=uv*expanded/radius;
    result.Color=stamp.Color;
    result.Blur=stamp.Options.x;
    result.FillCanvas=stamp.Options.y;
    return result;
}
float4 PaintFragment(StampVertex input) : SV_Target0 {
    // Evaluate derivatives before the varying face-mask discard, preserving brush edge coverage on mask boundaries.
    float distance=length(input.UV);
    float edge=max(fwidth(distance),0.001);
    float alpha=input.Color.a*saturate((1-distance)/edge+0.5);
    // Keep blur zero bit-for-bit on the old path. Same curve as PaintBrushCoverage.Evaluate.
    if(input.Blur>0) {
        float t=saturate((distance-(1-input.Blur))/input.Blur);
        alpha*=1-t*t*(3-2*t);
    }
    if(input.FillCanvas>0.5) alpha=input.Color.a;
    float2 sampleUv=input.Position.xy/CanvasSize;
    bool inside=false;
    [loop] for(int index=0;index<(int)ClipMeta.x;index++) {
        float2 a=ClipPoints[index*3].xy,b=ClipPoints[index*3+1].xy,c=ClipPoints[index*3+2].xy;
        float2 ab=b-a,bc=c-b,ca=a-c,ap=sampleUv-a,bp=sampleUv-b,cp=sampleUv-c;
        if(ab.x*(c.y-a.y)-ab.y*(c.x-a.x)==0) continue;
        float x=ab.x*ap.y-ab.y*ap.x,y=bc.x*bp.y-bc.y*bp.x,z=ca.x*cp.y-ca.y*cp.x;
        if((x>=0&&y>=0&&z>=0)||(x<=0&&y<=0&&z<=0)) { inside=true; break; }
    }
    if(!inside) discard;
    return float4(input.Color.rgb*alpha,alpha);
}
)HLSL";
/// <summary>Native copy of the generic HelEngine PaintFace.hlsl contract for the normal authored-material bridge.</summary>
inline const std::string Win32PaintFaceSource = DirectX11OutputUiShader+R"HLSL(// Uses the engine's existing fixed 224-byte transform binding and top-origin mesh UVs.
cbuffer TransformBuffer : register(b0) {
    float4x4 World;
    float4x4 WorldViewProjection;
    float4x4 WorldInverseTranspose;
    float4 CameraPosition;
    float4 MaterialFeatures;
};
cbuffer PaperAppearance : register(b1) {
    float4 BaseColor;
    // X selects raster-front convention (+1 for preserved indices); Y/Z map original base UVs into the physical paint canvas.
    float4 PrintedSide;
};
Texture2D<float4> BaseImage : register(t0);
Texture2D<float4> Overlay : register(t1);
SamplerState LinearClamp : register(s0);
struct FaceInput { float3 Position : POSITION0; float3 Normal : NORMAL0; float2 UV : TEXCOORD0; };
struct FaceVertex { float4 Position : SV_Position; float2 UV : TEXCOORD0; };
FaceVertex PaintFaceVertex(FaceInput input) {
    FaceVertex result;
    result.Position=mul(float4(input.Position,1),WorldViewProjection);
    result.UV=input.UV;
    return result;
}
float4 PaintFaceFragment(FaceVertex input,bool front : SV_IsFrontFace) : SV_Target0 {
    // Layer textures store premultiplied RGB; ordinary material blending consumes straight RGBA.
    if(PrintedSide.w>0.5) {
        float4 layer=BaseImage.Sample(LinearClamp,input.UV);
        float4 color=float4(layer.a>0.000001 ? layer.rgb/layer.a : float3(0,0,0),layer.a)*BaseColor;
        return float4(OutputUiColor(color.rgb),color.a);
    }
    // Renderer explicitly uses counterclockwise front faces. PrintedSide converts the preserved source winding once.
    bool printed=PrintedSide.x==0 || (PrintedSide.x>0 ? front : !front);
    if(!printed) return float4(OutputUiColor(float3(1,1,1)),1);
    float4 base=BaseImage.Sample(LinearClamp,input.UV)*BaseColor;
    float4 ink=Overlay.Sample(LinearClamp,input.UV*PrintedSide.yz);
    // Composite straight base onto opaque paper, then premultiplied ink once. Ink never mutates the base.
    float3 paper=base.rgb*base.a+(1-base.a);
    return float4(OutputUiColor(ink.rgb+paper*(1-ink.a)),1);
}
)HLSL";
}

