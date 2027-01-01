"""Check early-occlusion history rejection against the original predicate."""
from pathlib import Path
import random

root = Path(__file__).resolve().parents[2]
shader = (root / 'src/shaders/slang/programs/terrain_cull.slang').read_text()
graph = (root / 'src/shaders/hlsl/terrain_cull_graph.hlsl').read_text()
for text, predicate in ((shader, 'if (previous == 0u)'), (graph, 'if (push.mode == 1u && visibility[i] == 0u)')):
    # The shared early section path, not the independent shadow branch.
    gate = text.index(predicate)
    assert gate < text.index('SectionRecord r = unpackSection(records[i]);', gate)
    assert text.count(predicate) == 1
assert shader.index('previous = visibility[i];') < shader.index('if (previous == 0u)')

rng = random.Random(729343)
old_reads = new_reads = 0
for _ in range(200_000):
    mode = rng.randrange(4)
    visibility = rng.randrange(3)
    alive = all(rng.randrange(5) != 0 for _ in range(3))
    seen = bool(rng.randrange(2))
    if mode == 3:
        # Shadow culling has separate bounds and never depends on history.
        continue
    old_reads += 1
    old = (alive and (mode == 0 or (mode == 1 and visibility != 0)),
           mode == 2 and alive and seen and visibility == 0,
           int(alive and seen) if mode == 2 else visibility)
    if mode == 1 and visibility == 0:
        new = (False, False, visibility)
    else:
        new_reads += 1
        new = (alive and mode in (0, 1),
               mode == 2 and alive and seen and visibility == 0,
               int(alive and seen) if mode == 2 else visibility)
    assert old == new
assert new_reads < old_reads
print(f'200000 modeled cull cases: {old_reads} -> {new_reads} section reads (mixed modes)')

# In fixed-slot mode only geometry updates can change words 2..4. Exercise
# truncation, regrowth, edits, failed submission and camera-only dispatches.
fixed = (root / 'src/shaders/slang/programs/chunk_cull.slang').read_text()
assert fixed.index('commands[at + 1]') < fixed.index('if (params.reuseCommandTail') < fixed.index('commands[at + 2]')
records, commands = [], []
valid = False
reuses = 0
for frame in range(1000):
    previous = records.copy()
    if frame % 7 == 0:
        size = rng.randrange(1, 200)
        records = records[:size]
        while len(records) < size:
            records.append((rng.randrange(5000), rng.randrange(1, 200)))
    if frame % 5 == 0:
        records[rng.randrange(len(records))] = (rng.randrange(5000), rng.randrange(1, 200))
    if frame % 23 == 0:
        commands.clear()
        valid = False
    reuse = valid and records == previous[:len(records)] and len(records) <= len(commands)
    reuses += reuse
    visible = [rng.randrange(2) for _ in records]
    reference = [(n * v, v, start, 0, 0) for (start, n), v in zip(records, visible)]
    if reuse:
        commands = [(n * v, v, *cmd[2:]) for (_, n), v, cmd in zip(records, visible, commands)]
    else:
        commands = reference.copy()
    assert commands == reference
    valid = frame % 19 != 0
    if not valid:
        commands = [(0, 0, -1, -1, -1)] * len(records)
assert 0 < reuses < 1000
print(f'1000 fixed indirect frames matched full writes, including {reuses} camera-only updates')

# Compare partial fixed-slot dispatches to rewriting the entire indirect buffer.
assert 'uint i = params.recordBase + id.x;' in fixed
assert 'if (i >= params.recordCount)' in fixed
records = list(range(4096))
commands = []
valid = False
issued = full = 0
view = 0
for frame in range(1000):
    before = records.copy()
    if frame % 17 == 0:
        records = records[:rng.randrange(1000, 4097)]
        records.extend(rng.randrange(65536) for _ in range(rng.randrange(65)))
    for _ in range(1 + frame % 4):
        records[rng.randrange(len(records))] = rng.randrange(65536)
    changed = [i for i, record in enumerate(records) if i >= len(before) or record != before[i]]
    next_view = view + (frame % 8 == 0)
    if changed and valid and next_view == view:
        first, end = changed[0], changed[-1] + 1
    else:
        first, end = 0, len(records)
    expected = [(r, (r + next_view) % 7 != 0) for r in records]
    commands = (commands + [None] * len(records))[:len(records)]
    groups = (end - first + 63) // 64
    for tid in range(groups * 64):
        if first + tid < end:
            commands[first + tid] = expected[first + tid]
    assert commands == expected
    issued += groups
    full += (len(records) + 63) // 64
    view = next_view
    valid = frame % 19 != 0
    if not valid:
        commands.clear()
assert issued < full
print(f'1000 partial-dispatch frames matched, {full} -> {issued} modeled workgroups')
