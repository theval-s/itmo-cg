#include <metal_stdlib>
using namespace metal;

struct VertexOut {
    float4 pos [[position]];
    float2 uv;
};

constant float2 pos[6] = {
    float2(-1,-1),
    float2(-1, 1),
    float2( 1, 1),

    float2(-1,-1),
    float2( 1, 1),
    float2( 1,-1)
};

vertex VertexOut VSMain(
    uint vid [[vertex_id]]
) {
    VertexOut out;
    out.pos = float4(pos[vid], 0, 1);
    out.uv = pos[vid] * float2(0.5f, -0.5f)+0.5f;
    return out;
}

fragment float4 PSMain(
    VertexOut in [[stage_in]],
    depth2d<float>    depthTex [[texture(0)]]
) {
    constexpr sampler samp(filter::linear, address::clamp_to_edge);
    float d = depthTex.sample(samp, in.uv);

    d = pow(d, 20.0f);
    return float4(d,d,d,1);
}

