#include <metal_stdlib>
using namespace metal;

struct ConstBuffer {
    float4 offset;
};

struct VertexIn {
    float4 pos [[attribute(0)]];
    float4 col [[attribute(1)]];
};

struct VertexOut {
    float4 pos [[position]];
    float4 col;
    float2 uv;
};

vertex VertexOut VSMain(
    VertexIn in [[stage_in]],
    constant ConstBuffer& cb [[buffer(0)]]
) {
    VertexOut out;
    out.pos = in.pos + cb.offset;
    out.col = in.col;
    out.uv = in.pos.xy;
    return out;
}

fragment float4 PSMain(
    VertexOut in [[stage_in]]
) {
    float4 color = float4(0.231f, 0.953f, 0.988f, 1.0f);
    float2 uv = in.uv / float2(0.05f, 0.05f);
    float dist = length(uv);
    if(dist > 1.0f) discard_fragment();
    return color;
}

