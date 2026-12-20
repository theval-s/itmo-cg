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
};
vertex VertexOut VSMain(
    VertexIn in [[stage_in]],
    constant ConstBuffer& cb [[buffer(0)]]
) {
    VertexOut out;
    out.pos = in.pos + cb.offset;
    out.col = in.col;
    return out;
}

fragment float4 PSMain(
    VertexOut in [[stage_in]]
) {
    float4 color = float4(1.0f, 1.0f, 1.0f, 1.0f);
    return color;
}

