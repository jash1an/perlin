// conduit:optional-program
// conduit:targets spirv,dxil
[[vk::binding(0, 0)]] ByteAddressBuffer encoded : register(t0, space0);
[[vk::binding(1, 0)]] RWByteAddressBuffer vertices : register(u1, space0);
struct ExpandParams
{
    uint count;
    uint stride;
    uint base;
    uint pad;
};
[[vk::push_constant]] ConstantBuffer<ExpandParams> params : register(b0, space15);

// Adjacent lanes reconstruct adjacent vertices. No float conversion,
// interpolation or normal reconstruction takes place during expansion.
[numthreads(64, 1, 1)]
void csMain(uint3 id : SV_DispatchThreadID)
{
    uint v = id.x;
    if (v >= params.count)
        return;
    uint corner = v & 3u;
    uint at = encoded.Load((v >> 2u) * 4u) * 4u;
    uint modes = encoded.Load(at);
    uint high = 0u;
    at += 4u;
    if (params.stride > 8u)
    {
        high = encoded.Load(at);
        at += 4u;
    }
    uint dst = params.base + v * params.stride * 4u;
    if (params.stride == 5u && (modes >> 16u) == 65535u)
    {
        uint fields[5];
        [unroll] for (uint j = 0u; j < 5u; ++j)
        {
            uint values = encoded.Load(at + j * 4u);
            uint control = (modes >> (3u * j)) & 7u;
            uint selectB = ((control << 1u) >> corner) & 1u;
            fields[j] = (values >> (16u * selectB)) & 65535u;
        }
        vertices.Store(dst, fields[0] | (fields[1] << 16u));
        vertices.Store(dst + 4u, fields[2] | 0x3c000000u);
        vertices.Store(dst + 8u, encoded.Load(at + 20u));
        vertices.Store(dst + 12u, fields[3] | (fields[4] << 16u));
        vertices.Store(dst + 16u, encoded.Load(at + 24u));
        return;
    }
    for (uint c = 0u; c < params.stride; ++c)
    {
        if (c == 8u)
            modes = high;
        uint mode = modes & 15u;
        uint pick = mode == 8u ? corner : ((mode << 1u) >> corner) & 1u;
        vertices.Store(dst + c * 4u, encoded.Load(at + pick * 4u));
        at += mode == 8u ? 16u : mode == 0u ? 4u : 8u;
        modes >>= 4u;
    }
}
