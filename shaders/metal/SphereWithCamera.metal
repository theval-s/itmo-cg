#include <metal_stdlib>
using namespace metal;

struct ConstBuffer {
    float4x4 m;
};

struct VertexIn {
    float4 pos [[attribute(0)]];
    float4 col [[attribute(1)]];
};

struct VertexOut {
    float4 pos [[position]];
    float4 col;
};

vertex VertexOut VSMain(
    VertexIn in [[stage_in]],
    constant ConstBuffer& cb [[buffer(0)]]
) {
    VertexOut out;
    out.pos = float4(in.pos.xyz, 1.0f) * cb.m;
    out.col = in.col;
    return out;
}

fragment float4 PSMain(
    VertexOut in [[stage_in]]
) {
    return in.col;
}

