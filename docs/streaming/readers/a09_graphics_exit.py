"""Verify independent Release teardown events. No physical GPU memory inference."""
from collections import Counter
import json
from a09_a10_checkpoint import D, Path, read, require, pinned
from a09_gl_owner_join import desktop, BUFFERS, IMAGES


def inspect(report):
    result = desktop(report)
    identities = report['buffer_identities']
    names = {row['name'] for row in identities}
    require(len(names) == len(identities) == result['buffers'] and min(names) > 0, 'identity')
    counts, sizes = Counter(), Counter()
    for row in identities:
        require(row['retired_before_context'] and len(row['roles']) == 1, 'release')
        role = row['roles'][0]
        require(role in BUFFERS and row['logical_bytes'] >= 0, 'role')
        counts[role] += 1
        sizes[role] += row['logical_bytes']
    for role, record in report['buffers_before']['roles'].items():
        require((counts[role], sizes[role]) == (record['objects'], record['logical_bytes']), role)
    if 'visual_loader_concurrency' in report:
        loaders = report['visual_loader_concurrency']['loaders']
        require(set(loaders) == {'skeleton', 'item', 'gltf', 'rigid'}, 'loader set')
        require(all(not x['active'] and x['attempts'] == x['completed'] for x in loaders.values()), 'load')
        result['completed_loads'] = sum(x['completed'] for x in loaders.values())
    result['references'] = [report[k]['references'] for k in ('buffers_before', 'images_before')]
    return result


def cancellation(stop):
    for key in ('direct', 'runner'):
        row = stop[key]
        require(row['status'] == 'PASS' and all(row[k] for k in (
            'owners_retired', 'queued_cancelled', 'retired_after_release',
            'valid_worker_cancellation', 'no_publication')), key)


def normal_exit(doc):
    records = doc.get('logs', doc.get('artifacts'))
    links = {Path(x['path']).name: x for x in records}
    return pinned(links['desktop-normal-shutdown.json'])


def controls(doc, stop):
    def reject(check, obj):
        try:
            check(obj)
        except ValueError:
            return
        raise RuntimeError('invalid report accepted')

    first, second = doc['buffer_identities'][:2]
    original = first['name']
    first['name'] = second['name']
    reject(inspect, doc)
    first['name'] = original
    doc['buffer_identities'].pop()
    reject(inspect, doc)
    doc['images_before']['images'][0]['levels'][0]['logical_bytes'] += 1
    reject(desktop, doc)
    doc['images_before']['images'][0]['levels'][0]['logical_bytes'] -= 1
    doc['buffers_after']['unique_objects'] = 1
    reject(desktop, doc)
    doc['buffers_after']['unique_objects'] = 0
    del doc['owners']['geometry']
    reject(desktop, doc)
    stop['runner']['no_publication'] = False
    reject(cancellation, stop)


def main():
    spec = read(D / 'S4_02_A09_GRAPHICS_EXIT_2026_12_15.json')
    docs = {k: pinned(v) for k, v in spec['links'].items()}
    window = docs['visual_window']['result']
    roles = window['graphics']['roles']
    require(set(roles['buffers']) == BUFFERS and set(roles['images']) == IMAGES, 'role sets')
    for section in roles.values():
        require(all(row.get('shutdown') or row.get('separate') or
                    (row.get('separate_bytes', 0) > 0 and
                     row['separate_bytes'] == docs['gl_roles']['result']['observed'][name]) or
                    (name == 'greedy_batch' and row.get('alias')) for name, row in section.items()), 'routes')
    batch = docs['gl_roles']['result']['observed']['greedy_batch']
    require(batch['separate_objects'] == 0 and batch['shared_pool']['objects'] == 2, 'pool alias')
    expected = {f'W{i}' for i in [*range(38, 51), *range(59, 72)]}
    require(set(window['certificates']) == expected, 'coverage')
    original = pinned(docs['visual_window']['contract'])['rows']
    require(set(original) == expected, 'original rows')
    for key, row in original.items():
        cert = pinned(dict(path=D / row['certificate'], sha256=row['sha256']))
        require(cert['status'] == window['certificates'][key], key)
    for key, row in docs['atlas']['result']['rows'].items():
        require(pinned(row['certificate'])['status'] == window['certificates'][key], key)
    events = docs['visual_events']['result']
    require(len(events['events']) == events['rejected_controls'] == 6 and events['matching_runs'] == 2, 'events')
    runs = {k: inspect(normal_exit(docs[k])) for k in ('item_frame', 'loader_counts', 'gui_overlap', 'watchdog_exit')}
    watchdog = docs['watchdog_exit']
    stop = pinned(next(x for x in watchdog['artifacts'] if Path(x['path']).name == 'generation-shutdown.json'))
    cancellation(stop)
    for name in ('full', 'flat'):
        profile = docs['phase']['result']['profiles'][name]
        cancellation(profile['stop'])
        cycles = profile['scheduler']['cycles']
        require(len(cycles) == 3 and all(c['old_payloads_retired'] and c['successor_callbacks']
                                         and c['visible_pairs_upper'] == 1 for c in cycles), 'successor')
    fast = pinned(spec['fast'])
    receipt = fast['actual_cpp_receipt']
    last = receipt['last_in_process']
    require(fast['root_accepted'] and fast['independent_check']['status'] == 'PASS' and
            receipt['status'] == 'PASS' and receipt['exit_code'] == 0 and last['busy_detach']
            and last['owners_retained'], 'fast detach')
    require(all(last[k] == receipt['before'][k] and last[k] for k in
                ('scheduler', 'populator', 'control', 'result_slots', 'buffer_budget')), 'held')
    require(not any(last[k] for k in ('active_published', 'queued_published',
                                      'active_token_current', 'queued_token_current')), 'publication')
    controls(normal_exit(watchdog), stop)
    print(json.dumps(dict(runs=runs, roles=len(BUFFERS) + len(IMAGES), controls=6,
                          fast_retained=True, generation_cycles=6)))


if __name__ == '__main__':
    main()
