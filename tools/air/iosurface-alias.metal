#include <metal_stdlib>
using namespace metal;
kernel void paint(texture2d<half,access::write> dst [[texture(0)]],uint2 p [[thread_position_in_grid]]) {
    if(p.x>=2 && p.x<15 && p.y>=1 && p.y<4)
        dst.write(half4(half(p.x+1),half(p.y+33),0,1),p);
}
kernel void probe(texture2d<half,access::read> src [[texture(0)]],
                  device ushort2 *values [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {
    values[p.y*17+p.x]=as_type<ushort2>(src.read(p).xy);
}
