#include <metal_stdlib>
using namespace metal;

struct Particle
{
    packed_float3 pos;          float energy;
    packed_float3 prevPos;      float size;
    packed_float3 velocity;     float sizeDelta;
    packed_float3 acceleration; float weight;
    float4 color;
    float4 colorDelta;
    float  weightDelta;  packed_float3 _pad;
};

struct ParticleCB {
    float4x4 VP;
    float4 camRight;
    float4 camUp;
    float4 origin;
    float4 force;
    float dt;
    uint emitCount;
    uint emitHead;
    uint maxParticles;
    float time;
    packed_float3 _pad;
};

struct ParticleShadowCB
{
    float4x4 lightVP;
    float4 lightDir;
};

uint Hash(uint x)
{
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16; return x;
}

float Rand(thread uint& state)
{
    state = Hash(state);
    return state * (1.0 / 4294967296.0);
}

[[max_total_threads_per_threadgroup(64)]]
kernel void CSEmit(
    uint id [[thread_position_in_grid]],
    constant ParticleCB& cb [[buffer(0)]],
    device Particle* particles [[buffer(16)]]
) {
    if(id >= cb.emitCount) return;

    uint slot = (cb.emitHead + id) % cb.maxParticles;
    uint seed = Hash(slot * 747796405u + as_type<uint>(cb.time) + id * 2891336453u);

    Particle p = {};

    float azimuth = Rand(seed) * 6.2831853f;
    float spread = Rand(seed) * 1.6f;
    float speed = mix(5.0f, 8.0f, Rand(seed));
    p.velocity = float3(cos(azimuth) * spread, speed, sin(azimuth) * spread);

    p.pos = cb.origin.xyz;
    p.prevPos = p.pos;
    p.acceleration = cb.force.xyz;
    p.energy = mix(1.2f, 2.0f, Rand(seed));
    p.size = mix(0.08f, 0.18f, Rand(seed));
    p.sizeDelta = 0.05f;
    p.weight = 1.0f;
    p.weightDelta = 0.0f;

    float3 rgb = float3(mix(0.3f, 0.6f, Rand(seed)), mix(0.7f, 0.9f, Rand(seed)), 1.0f);
    p.color = float4(rgb, 1.0f);
    p.colorDelta = float4(0,0,0,-1.0f/p.energy);

    particles[slot] = p;
}

[[max_total_threads_per_threadgroup(64)]]
kernel void CSSimulate(
    uint id [[thread_position_in_grid]],
    constant ParticleCB& cb [[buffer(0)]],
    device Particle* particles [[buffer(16)]],
    device uint* alive [[buffer(17)]],
    device atomic_uint* counter [[buffer(25)]]
) {
    if(id >= cb.maxParticles) return;

    Particle p = particles[id];
    if ( p.energy <= 0.f) return;

    p.energy -= cb.dt;
    if(p.energy <= 0.f) {
        p.energy = 0.f;
        particles[id] = p;
        return;
    }

    p.prevPos = p.pos;
    p.acceleration = cb.force.xyz * p.weight;
    p.velocity += p.acceleration * cb.dt;
    p.pos += p.velocity * cb.dt;
    p.size = max(p.size + p.sizeDelta * cb.dt, 0.0f);
    p.weight += p.weightDelta*cb.dt;
    p.color = saturate(p.color + p.colorDelta*cb.dt);

    particles[id] = p;
    uint i = atomic_fetch_add_explicit(counter, 1u, memory_order_relaxed);
    alive[i] = id;
}


struct PixelIn {
    float4 pos [[position]];
    float2 uv;
    float4 color;
};

vertex PixelIn VSMain(
    uint vid [[vertex_id]],
    uint instanceId [[instance_id]],
    constant ParticleCB& cb [[buffer(0)]],
    const device Particle* particles [[buffer(8)]],
    const device uint* alive [[buffer(9)]]
){
    PixelIn o;

    Particle p = particles[alive[instanceId]];
    const float2 corners[4] = {
        float2(-1,  1), float2( 1,  1), float2( 1, -1), float2(-1, -1)
    };
    const float2 c = corners[vid];
    float h = p.size * 0.5f;

    float3 worldPos = p.pos + (cb.camRight.xyz * c.x + cb.camUp.xyz*c.y) * h;
    o.pos = float4(worldPos, 1.0f) * cb.VP;
    o.uv = c*0.5f+0.5f;
    o.color = p.color;
    return o;
}

fragment float4 PSMain(
    PixelIn in [[stage_in]]
)
{
    float2 d = in.uv * 2.0f - 1.0f;
    float r = dot(d, d);
    float falloff = saturate(1.0f - r);
    falloff *= falloff;
    return float4(in.color.rgb, in.color.a * falloff);
}


vertex float4 VSShadow(
    uint vid [[vertex_id]],
    uint instanceId [[instance_id]],
    constant ParticleCB& cb [[buffer(0)]],
    constant ParticleShadowCB& scb [[buffer(1)]],
    const device Particle* particles [[buffer(8)]],
    const device uint* alive [[buffer(9)]]
){
    Particle p = particles[alive[instanceId]];

    float3 L = normalize(scb.lightDir.xyz);
    float3 up0 = abs(L.y) > 0.99f ? float3(1,0,0) : float3(0,1,0);
    float3 right = normalize(cross(up0, L));
    float3 up = cross(L, right);

    const float2 corners[4] = {
        float2(-1,  1), float2( 1,  1), float2( 1, -1), float2(-1, -1)
    };
    const float2 c = corners[vid];
    float h = p.size * 0.5f;

    float3 worldPos = p.pos + (right * c.x + up.xyz*c.y) * h;
    return float4(worldPos, 1.0f) * scb.lightVP;
}