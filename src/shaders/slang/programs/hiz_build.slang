[[vk::binding(0, 0)]] Texture2D<float> depthTex : register(t0, space0);
[[vk::binding(1, 0)]] RWStructuredBuffer<float> hiz : register(u1, space0);
#ifdef PERLIN_DEPTH_GATHER
[[vk::binding(2, 0)]] SamplerState depthClamp : register(s2, space0);
#endif

struct PushData
{
    uint srcWidth;
    uint srcHeight;
    uint dstWidth;
    uint dstHeight;
    uint srcOffset;
    uint fromDepth;
    uint outputLevels;
    uint paired;
    uint4 dstOffsets;
};
[[vk::push_constant]] ConstantBuffer<PushData> push : register(b0, space15);

groupshared float tile[64];

// The farthest of four depths, with 1 at the camera. Shader packs store the
// distance the other way round. Their values are coarser far away, so move
// the result back by more than the rounding error.
float farthest(float4 d)
{
    if (push.fromDepth == 2u)
        return max(1.0f - max(max(d.x, d.y), max(d.z, d.w)) - 3e-7f, 0.0f);
    return min(min(d.w, d.z), min(d.x, d.y));
}

float reduceSource(uint x, uint y)
{
    uint x1 = min(x + 1u, push.srcWidth - 1u);
    uint y1 = min(y + 1u, push.srcHeight - 1u);
    // Valid destination lanes always start within the source extent.
    // Select the source once and reuse row addresses for the four samples.
    if (push.fromDepth != 0u)
    {
#ifdef PERLIN_DEPTH_GATHER
        // Aim halfway between texel centers. Clamp replicates the last
        // column and row for odd dimensions, just like the four loads.
        float2 uv = float2(x + 1u, y + 1u) / float2(push.srcWidth, push.srcHeight);
        return farthest(depthTex.GatherRed(depthClamp, uv));
#else
        return farthest(float4(depthTex.Load(int3(int(x), int(y), 0)),
                               depthTex.Load(int3(int(x1), int(y), 0)),
                               depthTex.Load(int3(int(x), int(y1), 0)),
                               depthTex.Load(int3(int(x1), int(y1), 0))));
#endif
    }
    uint row0 = push.srcOffset + y * push.srcWidth;
    uint row1 = push.srcOffset + y1 * push.srcWidth;
    return min(min(hiz[row0 + x], hiz[row0 + x1]), min(hiz[row1 + x], hiz[row1 + x1]));
}

// terrain_cull expands both ends of each interval by one pixel. Mip zero
// is read only if BOTH expanded intervals still span <= 2 pixels, i.e.
// at a corner. An odd source extent can split its last pair across two
// texels. Higher levels are reduced from tile, never from these stores.
bool storeBase(uint2 p)
{
    return push.fromDepth == 0u || push.outputLevels == 1u ||
           ((p.x == 0u || p.x + 2u >= push.dstWidth) &&
            (p.y == 0u || p.y + 2u >= push.dstHeight));
}

#ifdef PERLIN_DEPTH_GATHER
// Clamp repeats the edge depth for incomplete quads. Only write real base
// coordinates, so no two lanes can race on a replicated boundary sample.
float depthPair(uint2 origin)
{
    float4 d;
    [unroll] for (uint i = 0u; i < 4u; ++i)
    {
        uint2 p = origin + uint2(i & 1u, i >> 1u);
        d[i] = reduceSource(p.x * 2u, p.y * 2u);
        if (storeBase(p) && p.x < push.dstWidth && p.y < push.dstHeight)
        {
            uint x = p.x == 0u ? 0u : p.x + 3u - push.dstWidth;
            uint y = p.y == 0u ? 0u : p.y + 3u - push.dstHeight;
            hiz[y * 3u + x] = d[i];
        }
    }
    return min(min(d.x, d.y), min(d.z, d.w));
}
#endif

[numthreads(8, 8, 1)]
void csMain(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint first = push.paired;
    uint width = ((push.dstWidth - 1u) >> first) + 1u;
    uint height = ((push.dstHeight - 1u) >> first) + 1u;
    uint levels = push.outputLevels - first;
    bool valid = id.x < width && id.y < height;
    if (levels <= 1u && !valid)
        return;
    // For normalized depth the identity for minimum is 1. Padding with
    // it instead of reloading the last texel gives the same valid mip values.
    // Every lane still reaches all shared-memory barriers.
    float d = 1.0f;
    if (valid)
    {
#ifdef PERLIN_DEPTH_GATHER
        if (first != 0u)
        {
            d = depthPair(id.xy * 2u);
            hiz[push.dstOffsets.y + id.y * width + id.x] = d;
        }
        else
#endif
        {
            d = reduceSource(id.x * 2u, id.y * 2u);
            if (storeBase(id.xy))
                hiz[push.dstOffsets.x + id.y * push.dstWidth + id.x] = d;
        }
    }
    if (levels <= 1u)
        return;
    // Put the four quadrants of each reduction in separate planes.
    // At level one each load spans 16 consecutive banks. At level two
    // the four surviving cells also occupy consecutive banks.
    uint x = lane & 7u, y = lane >> 3u;
    uint slot = (x >> 2u) | ((y >> 2u) << 1u) | ((x & 2u) << 1u) |
                ((y & 2u) << 2u) | ((x & 1u) << 4u) | ((y & 1u) << 5u);
    // Fold odd rows into the high Y bit for conflict-free wave32
    // writes. Even-row reduction anchors keep their original indices.
    tile[slot ^ ((y & 1u) << 1u)] = d;
    GroupMemoryBarrierWithGroupSync();
    // Keep the 16, 4 and 1 active lanes contiguous, including on wave32.
    // Each owns a disjoint region and overwrites just its top-left slot.
    for (uint level = 1u; level < levels; ++level)
    {
        uint side = 8u >> level;
        if (lane < side * side)
        {
            uint2 cell = uint2(lane & (side - 1u), lane >> (3u - level));
            uint at = level == 1u ? ((cell.x >> 1u) | ((cell.y >> 1u) << 1u) |
                                      ((cell.x & 1u) << 2u) | ((cell.y & 1u) << 3u)) : lane;
            uint stride = side * side;
            uint odd = level == 1u ? 2u : 0u;
            d = min(min(tile[at], tile[at + stride]), min(tile[(at + 2u * stride) ^ odd], tile[(at + 3u * stride) ^ odd]));
            if (level + 1u < levels)
                tile[at] = d;
            uint2 pos = group.xy * side + cell;
            uint w = ((width - 1u) >> level) + 1u;
            uint h = ((height - 1u) >> level) + 1u;
            if (pos.x < w && pos.y < h)
            {
                uint index = first + level;
                uint offset = index == 4u ? push.srcOffset : push.dstOffsets[index & 3u];
                hiz[offset + pos.y * w + pos.x] = d;
            }
        }
        // No subsequent shared-memory reader after the final output.
        if (level + 1u < levels)
            GroupMemoryBarrierWithGroupSync();
    }
}
