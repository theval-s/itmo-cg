#include <metal_stdlib>
using namespace metal;

struct VertexIn {
    float4 pos [[attribute(0)]];
    float4 col [[attribute(1)]];
};

struct VertexOut {
    float4 pos [[position]];
    float4 col;
};
vertex VertexOut VSMain(
    VertexIn in [[stage_in]]
) {
    VertexOut out;
    out.pos = in.pos;
    out.col = in.col;
    return out;
}

fragment float4 PSMain(
    VertexOut in [[stage_in]]
) {
    return in.col;
}

