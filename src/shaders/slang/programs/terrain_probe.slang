// conduit:optional-program
// conduit:targets spirv,dxil
// The secondary adapter only estimates cost. No visibility bit or draw
// command from this pass can suppress geometry on the presenting adapter.
struct SampleRecord
{
    float minY;
    float maxY;
    uint bucket;
    uint flags;
    int chunkX;
    int chunkZ;
    float side;
    uint faces[7];
};
struct Probe
{
    float4 planes[6];
    float4 camera;
    int2 center;
    int radius;
    uint count;
};
[[vk::push_constant]] ConstantBuffer<Probe> probe : register(b0, space15);
[[vk::binding(0, 0)]] StructuredBuffer<SampleRecord> samples : register(t0, space0);
[[vk::binding(1, 0)]] RWStructuredBuffer<uint> sums : register(u1, space0);
groupshared uint work[64];

uint estimate(SampleRecord r)
{
    if (r.bucket == 0xffffffffu)
        return 0u;
    int2 chunk = int2(r.chunkX, r.chunkZ);
    float3 lo = float3(float(chunk.x) * r.side, r.minY, float(chunk.y) * r.side);
    float3 hi = float3(lo.x + r.side, r.maxY, lo.z + r.side);
    if ((r.flags & 1u) == 0u && probe.radius > 0)
    {
        int2 d = max(abs(chunk - probe.center) - 1, int2(0, 0));
        if (any(d >= probe.radius) || d.x*d.x + d.y*d.y >= probe.radius*probe.radius)
            return 0u;
    }
    for (uint i = 0; i < 6; ++i)
    {
        float4 p = probe.planes[i];
        float3 v = float3(p.x >= 0 ? hi.x : lo.x, p.y >= 0 ? hi.y : lo.y,
                          p.z >= 0 ? hi.z : lo.z);
        if (dot(p.xyz, v) + p.w < 0)
            return 0u;
    }
    float m = probe.camera.w;
    float3 c = probe.camera.xyz;
    uint n = r.faces[3];
    if (m < 0 || c.x > lo.x - m) n += r.faces[0];
    if (m < 0 || c.y > lo.y - m) n += r.faces[1];
    if (m < 0 || c.z > lo.z - m) n += r.faces[2];
    if (m < 0 || c.z < hi.z + m) n += r.faces[4];
    if (m < 0 || c.y < hi.y + m) n += r.faces[5];
    if (m < 0 || c.x < hi.x + m) n += r.faces[6];
    return min(n, 0x03ffffffu);
}

[numthreads(64, 1, 1)]
void csMain(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex, uint3 group : SV_GroupID)
{
    uint value = 0;
    if (id.x < probe.count)
        value = estimate(samples[id.x]);
    work[lane] = value;
    GroupMemoryBarrierWithGroupSync();
    for (uint step = 32; step != 0; step >>= 1)
    {
        if (lane < step)
            work[lane] += work[lane + step];
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0)
        sums[group.x] = work[0];
}
