#include <metal_stdlib>
using namespace metal;

struct ShadowDepthCB {
    float4x4 lightWVP;
};

struct VSIn {
    float4 pos [[attribute(0)]];
};
struct VSOut {
    float4 pos [[position]];
};

vertex VSOut VSMain(
    VSIn in [[stage_in]],
    constant ShadowDepthCB& cb [[buffer(0)]]
) {
    VSOut out;
    out.pos = in.pos * cb.lightWVP;
    return out;
}

