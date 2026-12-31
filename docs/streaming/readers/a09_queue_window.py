"""Join Release vector requests with the synchronous loose Item Lab path."""
import hashlib
import json
from pathlib import Path

DOC = Path(__file__).resolve().parents[1]
ROOT = DOC.parents[1]
SPEC = json.loads((DOC / 'S4_02_A09_QUEUE_WINDOW_2026_12_13.json').read_bytes())


def require(ok, label):
    if not ok:
        raise ValueError(label)


def pinned(path, digest):
    data = path.read_bytes()
    require(hashlib.sha256(data).hexdigest() == digest, path.name)
    return data.decode('utf-8-sig')


def backing(cap):
    return cap * 216 + (39 if cap * 216 >= 4096 else 0)


def project(n):
    cap = peak = count = 0
    while cap < n:
        old = cap
        cap = max(old + 1, old + old // 2)
        peak = backing(old) + backing(cap)
        count += 1
    return count, peak, backing(cap), backing(cap) + scratch(n)


def scratch(n):
    return ((n + 1) // 2) * 216 if n > 36 else 0


def reconcile(data, src):
    scene = src['ItemLabSceneRenderer.cpp']
    loose = scene[scene.index('CreatureDrawQueue queue;'):scene.rindex('return result.Take();')]
    require('UItemInspectionScope inspection({id, path, asset});' in scene
            and loose.count('SubmitLoose(') == 1 and 'queue, id, vp' in loose
            and loose.rstrip().endswith('}') and 'queue.Flush(sink);' in loose, 'local')
    drawer = src['WornEquipmentDrawer.cpp']
    submit = drawer.split('bool WornEquipmentDrawer::SubmitLoose(', 1)[1].split('if (auto asset = LoadItemGltf', 1)[0]
    require('ResolveGltfAbs(id)' in submit and 'FindSurface(surfacePath)' in submit
            and submit.count('QueueItemSurface(&queue, surface, surfacePath') == 1
            and 'return false;' in submit, 'surface route')
    surface = drawer[drawer.index('void QueueItemSurface('):drawer.index('struct WornItemLocal')]
    require('source->Id == id' in src['ItemInspectionSource.h']
            and 'return source->Path;' in drawer and 'source->Path == path' in drawer
            and 'return source->Asset;' in drawer and 'item->Asset = asset;' in surface
            and surface.count('queue->Push(') == 1, 'alias')
    geo = data['ACTOR_INLINE']['geometry']
    require(geo['root_request'] == 5320 and geo['geometry_inline'] == 5304
            and geo['backing'] == backing(geo['capacity']) == project(37)[2], 'root')
    rows = data['ACTOR_GROWTH']['rows']
    require([r[:2] for r in rows] == [[n, m] for n in SPEC['cases'] for m in range(2)], 'coverage')
    for n, mode, count, peak, retained, flush in rows:
        require((count, peak, retained) == project(n)[:3], 'growth')
        require(flush == project(n)[3], 'flush')
    sorts = data['ACTOR_SORT']['rows']
    require(len(sorts) == 33, 'sort coverage')
    for n, mode, width, upper, peak, failures in sorts:
        slots = scratch(n) // 216
        expected = [slots, slots // 2, 0][mode]
        require(width == 216 and upper == scratch(n) and peak == expected * width
                and failures == [0, int(slots > 0), slots.bit_length()][mode], 'sort')
    trials = data['ACTOR_PRODUCERS']['trials']
    require(len(trials) == 2 and trials[0] == trials[1], 'producer')
    frame = trials[0]['frame']
    require(frame['submitted'] == frame['request_upper'] == 10
            and project(10)[1:] == (frame['push_upper_bytes'], trials[0]['queue_bytes'],
                                    frame['flush_upper_bytes']), 'producer projection')
    native = data['LAB_LEDGER']['result']['native_publication']['rows']
    require(len(native) == 20 and max(r['outputs'] for r in native) == 3, 'publication')
    result = []
    for n in SPEC['cases']:
        _, push, retained, flush = project(n)
        root = geo['root_request']
        result.append(dict(requests=n, push=root + push, flush=root + flush,
                           retained=root + retained, retained_with_loose=root + retained + project(1)[2]))
    return result


def main():
    data = {k: json.loads(pinned(DOC / f'S4_02_A09_{k}_PROGRESS_2026_12_13.json', h))
            for k, h in SPEC['inputs'].items()}
    src = {Path(p).name: pinned(ROOT / p, h) for p, h in SPEC['sources'].items()}
    windows = reconcile(data, src)
    rejected = []
    for label in ('growth', 'flush', 'alias', 'root', 'coverage'):
        trial = json.loads(json.dumps(data))
        sources = src.copy()
        rows = trial['ACTOR_GROWTH']['rows']
        if label == 'growth':
            rows[-1][4] -= 39
        elif label == 'flush':
            rows[-1][5] += rows[-1][3]
        elif label == 'alias':
            key = 'WornEquipmentDrawer.cpp'
            sources[key] = sources[key].replace('item->Asset = asset;', 'item->Asset = clone(asset);')
        elif label == 'root':
            trial['ACTOR_INLINE']['geometry']['root_request'] = 0
        else:
            rows.pop()
        try:
            reconcile(trial, sources)
        except ValueError as exc:
            require(str(exc) == label, 'unexpected rejection')
            rejected.append(label)
        else:
            raise RuntimeError(label)
    out = ROOT / SPEC['artifact']
    out.parent.mkdir(parents=True, exist_ok=True)
    groups = data['PROVIDER_WINDOW']['result']['groups']
    result = dict(windows=windows, rejected=rejected,
                  open_gates={k: groups[k]['gate'] for k in ('W38-W50', 'W59-W71')},
                  remaining=['Frame-specific initial capacity and live producer counts, request state and path allocations',
                             'Overlapping renderer, cache, appearance and diagnostic allocations on native routes',
                             'GL upload, GUI and readback lifetimes across frame boundaries and physical retirement'],
                  scope='Conditional Release requested bytes for geometry root and queue vectors only. '
                        'Cold growth, flush and retained plus loose are separate. No native co-occurrence, '
                        'request payload, stack, allocator overhead, physical GL or global bound claimed.')
    out.write_text(json.dumps(result, indent=2) + '\n', encoding='utf8')
    print(result)


if __name__ == '__main__':
    main()
