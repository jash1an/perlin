// conduit:optional-program
// conduit:targets spirv,dxil
[[vk::binding(0, 0)]] StructuredBuffer<uint> pixels : register(t0, space0);

struct TileParams { uint side; };
[[vk::push_constant]] ConstantBuffer<TileParams> params : register(b0, space15);

float4 vsMain(uint vertex : SV_VertexID) : SV_Position
{
    return float4(vertex == 1u ? 3.0 : -1.0, vertex == 2u ? 3.0 : -1.0, 0.0, 1.0);
}

uint4 fetchPixel(uint base, int2 p)
{
    uint value = pixels[base + uint(p.y * int(params.side) + p.x)];
    return (uint4(value) >> uint4(0, 8, 16, 24)) & 255u;
}

uint4 bleedPixel(uint base, int2 p)
{
    uint4 color = fetchPixel(base, p);
    if (color.a != 0u)
        return color;
    uint3 sum = 0;
    uint n = 0;
    for (int y = max(0, p.y - 1); y <= min(int(params.side) - 1, p.y + 1); ++y)
        for (int x = max(0, p.x - 1); x <= min(int(params.side) - 1, p.x + 1); ++x)
        {
            uint4 q = fetchPixel(base, int2(x, y));
            if (q.a != 0u)
            {
                sum += q.rgb;
                ++n;
            }
        }
    if (n != 0u)
        color.rgb = sum / n;
    return color;
}

// Each tile stores its base immediately followed by its first mip. Every
// readback row occupies exactly one 256-byte transfer pitch.
float4 fsMain(float4 position : SV_Position) : SV_Target
{
    uint2 pos = uint2(position.xy);
    uint side = params.side;
    uint area = side * side;
    uint stride = area + area / 4u;
    uint linearIndex = pos.y * 64u + pos.x;
    uint base = (linearIndex / stride) * area;
    uint i = linearIndex % stride;
    if (i < area)
        return float4(bleedPixel(base, int2(i % side, i / side))) / 255.0;
    i -= area;
    uint halfSide = side / 2u;
    int2 origin = int2(i % halfSide, i / halfSide) * 2;
    uint4 total = 0;
    uint3 sum = 0;
    uint n = 0;
    [unroll] for (int k = 0; k < 4; ++k)
    {
        uint4 q = bleedPixel(base, origin + int2(k & 1, k >> 1));
        total += q;
        if (q.a > 128u)
        {
            sum += q.rgb;
            ++n;
        }
    }
    uint4 result = (total + 2u) / 4u;
    if (n != 0u)
        result.rgb = (sum + n / 2u) / n;
    return float4(result) / 255.0;
}
