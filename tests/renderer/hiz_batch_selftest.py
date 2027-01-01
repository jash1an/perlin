"""Compare the tiled four-level reduction against one dispatch per mip.

This models the shader's group-local memory algorithm, not GPU execution.
"""
from pathlib import Path
import random


def stored(i, size):
    return i == 0 or i + 2 >= size


def check_footprints():
    # The sparse mip relies on the consumer's padding and mip choice.
    shaders = Path(__file__).resolve().parents[2] / "src/shaders/slang/programs"
    cull = (shaders / "terrain_cull.slang").read_text()
    build = (shaders / "hiz_build.slang").read_text()
    assert 'int2(lo * size) - 1' in cull and 'int2(hi * size) + 1' in cull
    assert 'firstbithigh(uint(max(extent - 1, 1)))' in cull
    assert 'level -= min(level - 1u, 2u)' in cull
    assert 'storeBase(id.xy)' in build and 'tile[slot ^ ((y & 1u) << 1u)] = d' in build
    # Exhaust both endpoints on one axis. Combining axes takes the larger
    # extent, so the other axis can only increase the shift.
    for size in range(1, 129):
        for lo in range(size + 1):
            for hi in range(lo, size + 1):
                p0, p1 = max(lo - 1, 0), min(hi + 1, size - 1)
                shift = max(1, p1 - p0).bit_length()
                assert 0 <= p0 >> shift <= p1 >> shift <= (size - 1) >> shift
                fine = min(shift, max(2, shift - 2))
                # The refined cells still cover every projected pixel.
                # Their union is a subset of the coarse footprint.
                first, last = p0 >> fine, p1 >> fine
                assert last - first < 5
                assert (p0 >> shift) << shift <= first << fine <= p0
                assert p1 < (last + 1) << fine <= ((p1 >> shift) + 1) << shift
                assert fine >= 2 or fine == shift
                if shift == 1:
                    for texel in range(p0 >> 1, (p1 >> 1) + 1):
                        assert stored(texel, (size + 1) // 2)


def reduce_level(src):
    h, w = len(src), len(src[0])
    return [[min(src[y][x], src[y][min(x+1,w-1)],
                 src[min(y+1,h-1)][x], src[min(y+1,h-1)][min(x+1,w-1)])
             for x in range(0,w,2)] for y in range(0,h,2)]


def reference(src):
    levels = []
    while True:
        src = reduce_level(src)
        levels.append(src)
        if len(src) == len(src[0]) == 1:
            return levels


def batch(src, count, pad_identity=False, from_depth=False):
    h, w = len(src), len(src[0])
    sizes = [((w-1 >> level)+1, (h-1 >> level)+1)
             for level in range(1,count+1)]
    results = [[[None]*dw for _ in range(dh)] for dw,dh in sizes]
    dw, dh = sizes[0]
    for gy in range(0,dh,8):
        for gx in range(0,dw,8):
            tile = [0]*64
            for ly in range(8):
                for lx in range(8):
                    px, py = gx+lx, gy+ly
                    if count == 1 and (px >= dw or py >= dh):
                        continue
                    if pad_identity and (px >= dw or py >= dh):
                        d = 65535  # identity for normalized 16-bit depth
                    else:
                        x, y = min(px,dw-1)*2, min(py,dh-1)*2
                        d = min(src[y][x], src[y][min(x+1,w-1)],
                                src[min(y+1,h-1)][x], src[min(y+1,h-1)][min(x+1,w-1)])
                    if count > 1:
                        slot = (lx>>2) | ((ly>>2)<<1) | ((lx&2)<<1) | ((ly&2)<<2) | ((lx&1)<<4) | ((ly&1)<<5)
                        tile[slot ^ ((ly&1)<<1)] = d
                    if px<dw and py<dh and (not from_depth or count == 1 or
                                            (stored(px, dw) and stored(py, dh))):
                        results[0][py][px] = d
            for level in range(1,count):
                stride = (8 >> level)**2
                lw, lh = sizes[level]
                side = 8 >> level
                for lane in range(side * side):
                    cx, cy = lane & (side - 1), lane >> (3 - level)
                    at = ((cx>>1) | ((cy>>1)<<1) | ((cx&1)<<2) | ((cy&1)<<3)) if level == 1 else lane
                    odd = 2 if level == 1 else 0
                    d = min(tile[at],tile[at+stride],tile[(at+2*stride)^odd],tile[(at+3*stride)^odd])
                    if level + 1 < count:
                        tile[at] = d
                    x, y = (gx >> level) + cx, (gy >> level) + cy
                    if x<lw and y<lh:
                        results[level][y][x] = d
    return results

check_footprints()
rng = random.Random(8675309)
sizes = [(1,1),(1,127),(127,1),(2,2),(3,5),(15,17),(16,16),(17,17),(63,65),(128,127)]
sizes += [(rng.randint(1,127),rng.randint(1,127)) for _ in range(1000)]
for w,h in sizes:
    src = [[rng.randrange(65536) for _ in range(w)] for _ in range(h)]
    want = reference(src)
    for pad_identity in (False, True):
        got = []
        source = src
        while len(got)<len(want):
            levels = batch(source,min(4,len(want)-len(got)),pad_identity,from_depth=not got)
            got.extend(levels)
            source = levels[-1]
        assert want[1:] == got[1:], (w,h,pad_identity)
        for y, row in enumerate(want[0]):
            for x, depth in enumerate(row):
                keep = len(want) == 1 or (stored(x, len(row)) and stored(y, len(want[0])))
                assert got[0][y][x] == (depth if keep else None), (w,h,x,y)
print(f'{len(sizes)} depth pyramids: all reachable samples match the full reference')
for w,h in [(1920,1080),(2560,1440),(3840,2160)]:
    levels = (max(w,h)-1).bit_length()
    print(f'{w}x{h}: {levels} -> {(levels+3)//4} dispatches and inter-dispatch/final barriers')

# Model the paired gather variant including out-of-image samples, sparse
# base writes, and reductions between lanes after the first two mips.
def paired(src, count):
    h, w = len(src), len(src[0])
    bw, bh = (w+1)//2, (h+1)//2
    dw, dh = (bw+1)//2, (bh+1)//2
    base = [[None]*bw for _ in range(bh)]
    second = [[None]*dw for _ in range(dh)]
    for y in range(dh):
        for x in range(dw):
            taps = []
            for i in range(4):
                px, py = 2*x+(i&1), 2*y+(i>>1)
                d = min(src[min(2*py+j, h-1)][min(2*px+k, w-1)]
                        for j in range(2) for k in range(2))
                if px < bw and py < bh and stored(px,bw) and stored(py,bh):
                    assert base[py][px] is None
                    base[py][px] = d
                taps.append(d)
            second[y][x] = min(taps)
    return [base,second] + (batch(second,count-2,True) if count > 2 else [])

for w,h in [(x,y) for x in range(1,42) for y in range(1,42)] + [(73,129),(321,181),(257,63)]:
    src = [[rng.randrange(65536) for _ in range(w)] for _ in range(h)]
    count = min(5,len(reference(src)))
    if count >= 2:
        got = paired(src,count)
        assert got[:2] == batch(src,2,True,True), (w,h)
        assert got[2:] == reference(src)[2:count], (w,h)
print('Paired gather matches sparse and dense mip values, including partial tiles')
for w,h in [(1920,1080),(2560,1440),(3840,2160)]:
    groups = lambda span: ((w+span-1)//span)*((h+span-1)//span)
    print(f'{w}x{h}: first dispatch {groups(16)} -> {groups(32)} workgroups')

# The expanded footprint can only reach the leftmost and final two base
# texels on each axis. Check remapping for all such intervals, including
# projections that round to the final pixel plus one.
for pixels in range(8, 8193):
    size = (pixels+1)//2
    packed = {0: 0, size-2: 1, size-1: 2}
    for lo in (0, 1, pixels-2, pixels-1, pixels):
        for hi in (lo, min(lo+1, pixels), pixels):
            p0, p1 = max(lo-1, 0), min(hi+1, pixels-1)
            if p1-p0 > 1:
                continue
            cells = range(p0//2, p1//2+1)
            indices = [0 if i == 0 else i-(size-3) for i in cells]
            assert indices == [packed[i] for i in cells]
            assert indices[-1]-indices[0] == len(indices)-1
print('Packed base corner addressing passed for dimensions 8 through 8192')

# For a failed parent at level >= 2, only children inside the expanded
# footprint are relevant. Include odd edges, thin rectangles and sky holes.
for trial in range(30000):
    w, h = rng.randint(1, 35), rng.randint(1, 35)
    x0, y0 = rng.randrange(w), rng.randrange(h)
    x1, y1 = rng.randrange(x0, w), rng.randrange(y0, h)
    cx, cy = rng.randrange(x0//2, x1//2+1), rng.randrange(y0//2, y1//2+1)
    values = {(x,y): rng.randrange(8) for x in range(cx*2, min(w,cx*2+2))
              for y in range(cy*2, min(h,cy*2+2))}
    nearest = rng.randrange(8)
    coarse = nearest < min(values.values())
    lo = max(cx*2,x0), max(cy*2,y0)
    hi = min(cx*2+1,x1), min(cy*2+1,y1)
    refined = coarse
    if not coarse and (lo != (cx*2,cy*2) or hi != (cx*2+1,cy*2+1)):
        refined = all(nearest < values[x,y] for y in range(lo[1],hi[1]+1)
                      for x in range(lo[0],hi[0]+1))
    assert refined == all(nearest < d for (x,y),d in values.items() if x0<=x<=x1 and y0<=y<=y1)
print('30000 boundary refinement cases match direct child coverage')

# Model two successive refinement steps. Each parent contains at most
# four by four dense descendants, with odd right/bottom edges.
extra = 0
for _ in range(50000):
    w, h = rng.randint(1, 4), rng.randint(1, 4)
    x0, y0 = rng.randrange(w), rng.randrange(h)
    x1, y1 = rng.randrange(x0, w), rng.randrange(y0, h)
    values = {(x, y): rng.randrange(10) for x in range(w) for y in range(h)}
    depth = rng.randrange(10)
    direct = all(depth < d for (x, y), d in values.items() if x0 <= x <= x1 and y0 <= y <= y1)
    coarse = depth < min(values.values())
    children = []
    for cy in range(y0 // 2, y1 // 2 + 1):
        for cx in range(x0 // 2, x1 // 2 + 1):
            cells = {p: d for p, d in values.items() if (p[0] // 2, p[1] // 2) == (cx, cy)}
            passed = depth < min(cells.values())
            fine = all(depth < d for (x, y), d in cells.items() if x0 <= x <= x1 and y0 <= y <= y1)
            children.append((passed, passed or fine))
    previous = coarse or all(a for a, _ in children)
    refined = coarse or all(b for _, b in children)
    assert refined == direct
    extra += refined and not previous
print(f'50000 second refinement cases matched direct tests, {extra} additional occlusions')
