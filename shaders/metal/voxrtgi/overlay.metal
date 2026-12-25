// Text panel on top of the image (StatsOverlay): the pixel looks up its character and then the bit in the font.
#include <metal_stdlib>
using namespace metal;
#include "font8x8.h"

struct PanelIn {
    float4 pos [[position]];
};

// Must match StatsOverlay::Panel.
constant uint COLUMNS = 40, ROWS = 26, LINE = 11;   // LINE = height of a line in font pixels
struct Panel {
    uint  x, y, scale;
    uint  marked;   // a bit per line: yellow
    uchar text[ROWS][COLUMNS];
};

vertex PanelIn OverlayVS(uint vid [[vertex_id]]) {
    return {float4(float2((vid << 1) & 2, vid & 2) * float2(2, -2) + float2(-1, 1), 0, 1)};   // the viewport cuts it to the panel
}

fragment float4 OverlayPS(PanelIn in [[stage_in]], constant Panel& panel [[buffer(0)]]) {
    const uint2 p    = (uint2(in.pos.xy) - uint2(panel.x, panel.y)) / panel.scale;
    const uint2 cell = p / uint2(8, LINE), bit = p % uint2(8, LINE);
    const uint  c    = panel.text[cell.y][cell.x];
    const bool  on   = c > ' ' && c <= '~' && bit.y < 8 && (FONT[c - ' '][bit.y] >> bit.x & 1);
    const float3 color = panel.marked >> cell.y & 1 ? float3(1, 0.85f, 0.2f) : 1;
    return on ? float4(color, 1) : float4(0, 0, 0, 0.7f);
}
