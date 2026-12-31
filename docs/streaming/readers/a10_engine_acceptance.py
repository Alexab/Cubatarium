"""Join the current engine admission proofs. Platform and motion gates stay in S6."""
import json
import subprocess
from pathlib import Path
from a09_queue_limits import D, read, verify, check


def coverage(files, changed):
    check(changed and changed <= files, 'uncovered A10 source')


def reuse(q):
    check(q['reused'] == 'Q04' and q['release'] == 16 and q['joint']['retired'], 'Q04 or generation')


def capture(f):
    check(f['status'] == 'PASS' and f['verified_images'] == f['verified_receipts'] == 8
          and f['retired_gpu_buffers'] == 3 and f['pack_bytes'] == 3 * f['frame_pixel_bytes']
          and f['codec_refusal_retried'] and f['file_open_refusal_recovered']
          and 0 < f['noise_demand'] <= f['noise_upper'], 'capture')


def main():
    spec = read(D / 'S4_02_A10_ENGINE_ACCEPTANCE_2026_12_16.json')
    hand = read(verify(spec['handoff']))
    prior = read(verify(spec['prior']))
    witness = read(prior['required_postcommit_witness']['path'])
    check(witness['receipt'] == spec['prior'] and witness['clean'] and prior['A09_complete']
          and witness['status'] == prior['required_postcommit_witness']['status'], 'A09')
    check(hand['gates']['A10'] == spec['criteria'], 'approved criteria')
    groups = spec['groups']
    check(set(groups) == set(read(verify(spec['visual']))['result']['events']) and len(groups) == 6,
          'visual coverage')
    check({k for keys in groups.values() for k in keys} | {'queue_recheck'} == set(spec['inputs'])
          and len(spec['inputs']) == 13, 'inputs')
    sources, reports, artifacts = {}, {}, {}
    for key, link in spec['inputs'].items():
        r = reports[key] = read(verify(link))
        check(r['status'].startswith('PASS_A10_'), key)
        verify(r['contract'])
        sources.update({x['path']: x for x in r.get('sources', [])})
        artifacts[key] = {p.name: p for p in map(verify, r['artifacts'])}
        if 'components' in r:
            check(all(r['components'][k] == 'PASS' for k in
                      ('startup', 'runtime', 'normal_shutdown', 'build_provenance'))
                  and read(artifacts[key]['outcome.json'])['restored'], key)
    files = set(map(verify, sources.values()))
    changed = {Path(p).resolve() for p in subprocess.check_output(
        ['git', 'diff', '--name-only', witness['head'], spec['head'], '--', 'src'], text=True).splitlines()}
    coverage(files, changed)
    queue = reports['queue_recheck']
    verify(queue['reader'])
    q = queue['result']
    reuse(q)
    rows = read(D / 'S4_02_QUEUE_OUTCOME_LEDGER_2026_11_21.json')['source_limits']
    check([x['source'] for x in rows] == hand['source_entries'] == [x['source'] for x in q['mapping']]
          and len(rows) == 13, 'ledger entries')
    paths = list(map(verify, read(verify(queue['contract']))['sources']))
    check(paths == [Path(x['source']).resolve() for x in rows], 'queue hashes')
    route = {k: g.split('.')[1] for g in hand['cases'] for k in g.split('.')[1].split('_')}
    check(set(route) == {k for row in rows for k in row['queues']}, 'queue members')
    for row, mapped in zip(rows, q['mapping']):
        check({route[k] for k in row['queues']} == set(mapped['routes']), row['source'])
    verdicts = {'LIMIT-C1.' + g: 'REUSE' if g == 'Q04' else 'CHECK'
                for x in q['mapping'] for g in x['routes']}
    check(verdicts == hand['cases'] and len(verdicts) == 9, 'dispositions')
    check(all(c['pass'] and c['overflow_rejected'] and c['exact'] and c['restored']
              for c in reports['atlas_limits']['cases']) and len(reports['atlas_limits']['cases']) == 6, 'atlas')
    w = reports['preview_limits']['result']
    check(w['single_context'] and w['passed'] and w['cancelled']['retired'] == 2
          and w['closed']['retired'] == 2 + w['lab']['images'] + w['lab']['buffers'], 'preview')
    for i in (1, 2):
        t = read(artifacts['capture_limits'][f'trial{i}.json'])
        check(t['status'] == 'PASS', 'release')
        v = t['visual_loader_construction']
        check(v['admission'] == dict(limit=4, fifo=True, retired=True, retry=True, waiting=2)
              and v['borrowed_float_views'] and v['index_range_checked'] and v['extent_type_checked']
              and t['visual_cache_keys'] == reports['model_bytes']['controls'], 'loader')
        g = t['creature_item_icon_owner']
        check(g['generations']['lru'] and g['generations']['chunk_bytes'] == 1048576
              and g['lab_targets']['extent_refusals'] == 5 and g['staging']['order_verified'], 'targets')
        icon = t['inventory_icon_codec_owner']
        check(icon['side_limit'] == 512 and icon['token_bytes'] == 228
              and icon['after_refusal']['refusals'] == 2, 'icon')
        check(t['compute_gpu_storage']['max_transport_bytes'] == 16777216
              and t['effects_gpu_storage']['debris_full_bytes'] == 8248
              and t['geometry_gpu_storage']['same_size_refusal_retried'], 'draw')
        f = t['flight_capture_cpu_storage']
        capture(f)
    for fn, args in [(coverage, (files - changed, changed)), (reuse, (dict(q, reused=None),)),
                     (capture, (dict(f, retired_gpu_buffers=2),))]:
        try:
            fn(*args)
        except ValueError:
            continue
        raise RuntimeError(fn.__name__)
    print(json.dumps(dict(sources=len(files), changed=len(changed), artifacts=sum(map(len, artifacts.values())),
                          queue=q['mapping'], dispositions={k:'PASS' if v=='CHECK' else v for k,v in verdicts.items()},
                          visual={k:[reports[x]['status'] for x in keys] for k,keys in groups.items()},
                          negative_controls=3, preserved=prior['result']['preserved'])))


if __name__ == '__main__':
    main()
