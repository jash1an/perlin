"""Exercise the two-pass visibility protocol independently of a GPU driver."""
from pathlib import Path
import random

root = Path(__file__).resolve().parents[2]
shader = (root / 'src/shaders/slang/programs/terrain_cull.slang').read_text()
renderer = (root / 'src/client/systems/renderer/gpu/terrain/Culling.cpp').read_text()
assert 'kOptReuseCoarse = 32u' in shader and 'kOptReuseCoarse = 32u' in renderer
assert 'occluding && !graphPipeline && !PERLIN_ENV("PERLIN_NO_CULL_COARSE_REUSE")' in renderer
assert shader.index('if (was == kEarlyRejected)') < shader.index('SectionRecord r = unpackSection(records[i]);', shader.index('if (was == kEarlyRejected)'))
assert 'kEarlyAccepted = 1u' in shader and 'kEarlyRejected = 3u' in shader
assert '(!alive || previous != kEarlyAccepted)' in shader
assert shader.index('if (was == next)') < shader.index('visibility[i] = next;')
late = renderer.split('void GpuTerrain::RecordLate', 1)[1]
assert late.index('list.uav_barrier(visibility)') < late.index('list.set_pipeline(cullPipeline)')


def original(history, alive, seen):
    return alive and bool(history), alive and seen and not history, int(alive and seen)


def optimized(history, alive, seen, reuse=True):
    # Nonzero history is tested in the early pass. A work graph can skip
    # whole chunks, so its late pass must still run the coarse test.
    early = bool(history) and alive
    marker = history
    stores = 0
    if reuse and history and (not alive or history != 1):
        marker = 1 if alive else 3
        stores += 1
    if reuse and marker == 3:
        return (early, False, 0), 1, stores + 1
    accepted = reuse and marker == 1
    coarse_checks = int(bool(history)) + int(not accepted)
    if not accepted and not alive:
        if not reuse:
            marker = 0
            stores += 1
        return (early, False, marker), coarse_checks, stores
    if marker == int(seen):
        return (early, False, marker), coarse_checks, stores
    return (early, seen and marker == 0, int(seen)), coarse_checks, stores + 1


for previous in (0, 1, 2, 3, 0xffffffff):
    for alive in (False, True):
        for seen in (False, True):
            for reuse in (False, True):
                result, _, stores = optimized(previous, alive, seen, reuse)
                assert result == original(previous, alive, seen)
                if reuse and previous == result[2]:
                    assert stores == 0


rng = random.Random(31252)
old_checks = new_checks = 0
for _ in range(250_000):
    history = rng.randrange(2)
    alive = bool(rng.randrange(4))
    seen = bool(rng.randrange(4))
    actual, checks, _ = optimized(history, alive, seen)
    assert actual == original(history, alive, seen)
    old_checks += 1 + history
    new_checks += checks
assert new_checks < old_checks

# Exercise consecutive frames with camera/occluder movement and disabled
# occlusion between them. Mode 0 leaves history untouched in both paths.
history = [0] * 1024
for frame in range(150):
    for i, previous in enumerate(history):
        alive, seen = bool(rng.randrange(3)), bool(rng.randrange(4))
        if frame % 7 == 0:
            continue
        actual, _, _ = optimized(previous, alive, seen, reuse=frame % 11 != 0)
        assert actual == original(previous, alive, seen)
        history[i] = actual[2]
print(f'250000 independent and 150 sequential frames of modeled visibility: {old_checks} -> {new_checks} coarse tests in independent cases')
