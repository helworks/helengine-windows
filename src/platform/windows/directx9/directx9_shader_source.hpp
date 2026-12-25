#pragma once
namespace helengine::windows {
    /// Shader Model 3 stages preserve Core row-vector transforms and byte-exact binary opacity cutoff.
    inline constexpr char DirectX9ShaderSource[]=R"hlsl(
row_major float4x4 world:register(c0);
row_major float4x4 normalMatrix:register(c4);
row_major float4x4 vp:register(c8);
float4 directions[4]:register(c12);
float4 colors[4]:register(c16);
float4 unlit:register(c20);
sampler2D diffuse:register(s0);
float4 tint:register(c0);
float4 alphaMode:register(c1);
struct Varying {float4 position:POSITION;float3 light:TEXCOORD0;float2 uv:TEXCOORD1;};
Varying VS(float3 p:POSITION,float3 n:NORMAL,float2 uv:TEXCOORD0) {
    Varying o;o.position=mul(mul(float4(p,1),world),vp);
    n=mul(n,(float3x3)normalMatrix);n*=rsqrt(max(dot(n,n),1e-18));
    float3 light=.22;
    [unroll] for(int i=0;i<4;++i) light+=saturate(dot(n,directions[i].xyz))*colors[i].rgb*.32;
    o.light=lerp(sqrt(light),1,unlit.x);o.uv=uv;return o;
}
float4 PS(float3 light:TEXCOORD0,float2 uv:TEXCOORD1):COLOR0 {
    float4 pixel=tex2D(diffuse,uv)*tint;
    if(alphaMode.x>0) clip(pixel.a-alphaMode.y);
    return float4(pixel.rgb*light,pixel.a);
}
)hlsl";
}
