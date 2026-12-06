#include <metal_stdlib>
using namespace metal;
vertex float4 pass_vertex(uint i [[vertex_id]]) {
    float2 p[] = {float2(-1,-1), float2(3,-1), float2(-1,3)};
    return float4(p[i],0,1);
}
fragment half4 pass_pixel() { return half4(0,1,0,1); }
