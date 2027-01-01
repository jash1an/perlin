// conduit:optional-program
// conduit:targets spirv,dxil
[[vk::binding(0, 0)]] StructuredBuffer<uint> masks : register(t0, space0);
[[vk::binding(1, 0)]] RWStructuredBuffer<uint> plans : register(u1, space0);
struct Batch { uint count; };
[[vk::push_constant]] ConstantBuffer<Batch> batch : register(b0, space15);

// Eight orientations of the same constrained plane. Each column of
// scratch has one lane per orientation, so neighboring lanes use separate banks.
groupshared uint sourceRows[48];
groupshared uint cells[128];
groupshared uint across[128];
groupshared uint below[128];
groupshared uint meshQuads[2048];
groupshared uint scores[8];
groupshared uint winner;

uint indexOf(uint dir, uint x, uint y)
{
    if ((dir & 1u) != 0u) x = 15u - x;
    if ((dir & 2u) != 0u) y = 15u - y;
    return (dir & 4u) != 0u ? (x * 16u + y) : (y * 16u + x);
}

uint boundary(uint a, uint b)
{
    uint i = min(a, b);
    uint row = (a >> 4u) == (b >> 4u) ? 16u : 32u;
    return (sourceRows[row + (i >> 4u)] >> (i & 15u)) & 1u;
}

[numthreads(64, 1, 1)]
void csMain(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    if (group.x >= batch.count)
        return;
    uint base = group.x * 9u;
    uint edges = masks[base];
    if (lane < 48u)
    {
        uint data = 0u;
        if (lane < 16u)
            data = masks[base + 1u + lane / 2u];
        else if (edges != 0u)
            data = masks[edges + (lane - 16u) / 2u];
        sourceRows[lane] = (data >> ((lane & 1u) * 16u)) & 65535u;
    }
    GroupMemoryBarrierWithGroupSync();
    uint dir = lane & 7u;
    for (uint row = lane >> 3u; row < 16u; row += 8u)
    {
        uint live = 0u, right = 0u, down = 0u;
        for (uint x = 0u; x < 16u; ++x)
        {
            uint i = indexOf(dir, x, row);
            live |= ((sourceRows[i >> 4u] >> (i & 15u)) & 1u) << x;
            if (edges != 0u)
            {
                if (x < 15u) right |= boundary(i, indexOf(dir, x + 1u, row)) << x;
                if (row < 15u) down |= boundary(i, indexOf(dir, x, row + 1u)) << x;
            }
        }
        uint slot = row * 8u + dir;
        cells[slot] = live;
        across[slot] = right;
        below[slot] = down;
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane < 8u)
    {
        uint count = 0u;
        for (uint y = 0u; y < 16u; ++y)
        {
            uint start = y * 8u + dir;
            while (cells[start] != 0u)
            {
                uint x = firstbitlow(cells[start]);
                uint w = firstbitlow(~(cells[start] >> x) | ((across[start] >> x) << 1u));
                uint mask = ((1u << w) - 1u) << x;
                uint h = 0u;
                for (uint k = start; k < 128u; k += 8u)
                {
                    if ((cells[k] & mask) != mask || (across[k] & mask & (mask >> 1u)) != 0u)
                        break;
                    cells[k] &= ~mask;
                    ++h;
                    if ((below[k] & mask) != 0u)
                        break;
                }
                uint a = indexOf(dir, x, y);
                uint b = indexOf(dir, x + w - 1u, y + h - 1u);
                uint x0 = min(a & 15u, b & 15u), y0 = min(a >> 4u, b >> 4u);
                uint dx = max(a & 15u, b & 15u) - x0, dy = max(a >> 4u, b >> 4u) - y0;
                meshQuads[count * 8u + dir] = x0 | (y0 << 4u) | (dx << 8u) | (dy << 12u);
                ++count;
            }
        }
        scores[dir] = count * 8u + dir;
    }
    GroupMemoryBarrierWithGroupSync();
    uint dst = group.x * 129u;
    if (lane == 0u)
    {
        uint best = scores[0];
        for (uint i = 1u; i < 8u; ++i)
            best = min(best, scores[i]);
        winner = best;
        plans[dst] = best >> 3u;
    }
    GroupMemoryBarrierWithGroupSync();
    uint total = winner >> 3u;
    for (uint j = lane * 2u; j < total; j += 128u)
    {
        uint at = j * 8u + (winner & 7u);
        uint pair = meshQuads[at];
        if (j + 1u < total)
            pair |= meshQuads[at + 8u] << 16u;
        plans[dst + 1u + j / 2u] = pair;
    }
}
