#include <metal_stdlib>
using namespace metal;

struct FetchTargets {
    half4 first [[color(0)]];
    half4 second [[color(1)]];
};

vertex float4 fbf_vertex(uint vertex_id [[vertex_id]])
{
    float2 xy = vertex_id == 0 ? float2(-1, -1) :
                vertex_id == 1 ? float2(3, -1) : float2(-1, 3);
    return float4(xy, 0, 1);
}

// Binary channel values survive half and BGRA8 conversion without a tolerance.
fragment FetchTargets fbf_seed(float4 position [[position]])
{
    uint2 p = uint2(position.xy);
    p ^= p >> 6;
    return {half4(p.x & 1, (p.y >> 1) & 1, 0, 1),
            half4(1 - ((p.x >> 1) & 1), p.y & 1, 1, 0)};
}

fragment FetchTargets fbf_pass(half4 first [[color(0)]], half4 second [[color(1)]])
{
    return {first, second};
}

fragment FetchTargets fbf_swap(half4 first [[color(0)]], half4 second [[color(1)]])
{
    return {second, first};
}

// This deliberate wrong-target read must fail the same pixel comparisons.
fragment FetchTargets fbf_wrong_data1(half4 first [[color(0)]])
{
    return {first, first};
}

fragment FetchTargets seed_ms(uint s [[sample_id]]) {
    return {half4(s == 0, s == 1, s == 2, s == 3), half4(s != 0, s != 1, s != 2, s != 3)};
}
fragment FetchTargets swap_ms(uint s [[sample_id]], half4 a [[color(0)]], half4 b [[color(1)]]) {
    return s < 4 ? FetchTargets{b, a} : FetchTargets{a, b};
}
fragment half4 extract_ms(float4 p [[position]], texture2d_ms<half, access::read> t [[texture(0)]]) {
    return t.read(uint2(p.xy), uint(p.x) & 3);
}
