"""Reconcile the observed W261 vector with the all-visible projection."""
import json
from copy import deepcopy
from pathlib import Path

from a09_queue_window import DOC, ROOT, backing, pinned, require, scratch

spec = json.loads((DOC / 'S4_02_A09_QUEUE_FRAME_2026_12_13.json').read_bytes())
native, window = [json.loads(pinned(DOC / Path(r['path']).name, r['sha256']))['result']
                  for r in spec['inputs']]
record = next(r for r in native['evidence'] if r['path'].endswith('desktop-normal-shutdown.json'))
actors = json.loads(pinned(Path(record['path']), record['sha256']))['dynamic_mesh_storage']['actors']


def check(a):
    f = a['frame_sources']
    retained = a['draw_requests']
    after = a['after_one_append']
    require(f == native['frame'] and retained == native['retained'] == 15
            and f['submitted'] == 38, 'count')
    cap = f['initial_capacity']
    require(cap == 28 and retained < cap and after['capacity'] == cap
            and after['replacement_bytes'] == 0, 'capacity')
    require(a['sort_scratch_upper_bytes'] == scratch(retained) == 0, 'scratch')
    require(after['retained_bytes'] == backing(cap) == after['flush_peak_bytes'], 'domain')
    upper = f['capacity_upper']
    require(upper == cap + cap // 2 and f['request_upper'] <= upper
            and f['push_upper_bytes'] == backing(cap) + backing(upper)
            and f['flush_upper_bytes'] == backing(upper) + scratch(f['request_upper']), 'upper')
    root = window['windows'][0]['retained']
    return dict(submitted=f['submitted'], retained=retained, initial_capacity=cap,
                final_capacity=cap, vector_request=backing(cap), sort_request=scratch(retained),
                projected_push=f['push_upper_bytes'], projected_flush=f['flush_upper_bytes'],
                conditional_with_geometry_root=root + backing(cap), smoke=native['verdict'])


result = check(actors)
rejected = []
for label, field, value in [('count', 'draw_requests', 38), ('capacity', 'capacity', 42),
                            ('scratch', 'sort_scratch_upper_bytes', 4104),
                            ('domain', 'retained_bytes', native['dynamic']['actors']['resident_bytes'])]:
    trial = deepcopy(actors)
    target = trial if field in trial else trial['after_one_append']
    target[field] = value
    try:
        check(trial)
    except ValueError as exc:
        require(str(exc) == label, 'unexpected rejection')
        rejected.append(label)
    else:
        raise RuntimeError(label)
result['rejected'] = rejected
out = ROOT / spec['artifact']
out.parent.mkdir(parents=True, exist_ok=True)
out.write_text(json.dumps(result, indent=2) + '\n', encoding='utf8')
print(result)
