"""A09 covers engine ownership. Admission and platform budgets have separate gates."""
import hashlib
import json
import subprocess
import sys
from a09_a10_checkpoint import D, Path, read, require, pinned


def verified(link):
    p = Path(link['path'])
    require(hashlib.sha256(p.read_bytes()).hexdigest() == link['sha256'], p)
    return p


def check_io(io):
    require(io['pool_lifetime']['native_exit_observed'] and io['pool_lifetime']['follows_normal_destruction']
            and io['retired_credit_counters'] == 8 and io['returned_owner_retired']
            and io['cancelled_pending_retired'] and io['normal_shutdown_drained'], 'IO owners')
    for key in ('active_codec_execution', 'active_codec_shared_pool'):
        row = io[key]
        require(row['dedicated_writer'] == (key == 'active_codec_execution'), 'writer')
        require(row['participants'] == sum(row[k] for k in ('read_workers', 'write_workers', 'flag_workers'))
                and row['shared_credit_visible_in_partial'] and row['repeated_delivery_refused'], key)
        fields = ('joined_local_bytes', 'shared_backing_bytes', 'queued_or_active_callable_bytes',
                  'queued_or_active_capture_bytes', 'pool_slots_bytes', 'completion_slots_bytes',
                  'returned_slots', 'returned_backing', 'disk_index_bytes')
        require(row['joined_requested_bytes'] == sum(row[k] for k in fields), 'shared IO')
    require(io['worker_stages']['flags_snapshot_retired_before_replace'], 'snapshot')


def main():
    spec = read(D / 'S4_02_A09_ENGINE_ACCEPTANCE_2026_12_15.json')
    docs = {k: pinned(link) for k, link in spec['links'].items()}
    plan = read(D / 'ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json')
    a = plan['steps'][8]
    require(a['acceptance'] == spec['criteria'] and a['case_ids'] == spec['cases'], 'scope')
    require(all(card['status'] == 'COMPLETE' for card in plan['steps'][:8]), 'dependencies')
    handoff = pinned(spec['handoff'])
    for card in plan['steps']:
        if card['id'] in handoff['gates']:
            require(all(g in card['acceptance'] for g in handoff['gates'][card['id']]), card['id'])
    for k in spec['rerun']:
        link = docs['queue_limits']['join_reader'] if k == 'limit_join' else docs[k]['reader']
        result = subprocess.check_output([sys.executable, '-B', str(verified(link))], timeout=90)
        require(json.loads(result) == docs[k]['result'], k)
    io = docs['io_retirement']
    check_io(pinned(next(x for x in io['logs'] if Path(x['path']).name == 'io.json')))
    require(docs['allocator']['result']['lifetime']['final_credits_zero']
            and docs['allocator']['result']['weak_final'] == 0, 'returned controls')
    phases = docs['diagnostic_thread']['result']['phases']
    seen = set()
    for data in phases.values():
        owners = data['owners']
        require(sum(o['active'] for o in owners.values()) == data['registered'], 'active')
        for k, row in owners.items():
            require(row['entered'] == row['active'] + row['retired'], k)
            if row['entered']:
                seen.add(k)
    require(set(phases['terminal']['owners']) - seen == {'fluid_summary', 'sky_field'}, 'separate fixtures')
    require(docs['fluid_owner']['registered_cycles'] > 0 and not docs['fluid_owner']['after_join'], 'fluid')
    sky = docs['sky_owner']
    require(sky['runs_per_case'] == 10 and '100% tests passed' in verified(next(
        x for x in sky['logs'] if Path(x['path']).name == 'registered.log')).read_text(errors='replace'), 'sky')
    require(docs['watchdog_exit']['after']['components']['normal_shutdown'] == 'PASS', 'watchdog')
    for row in docs['w58_detach']['result']['cases'].values():
        require(row['gl']['bindings_cleared'] and row['gl']['framebuffer_retired']
                and row['status'] == 'FAIL', 'GL release vs driver')
    require(set(docs['tls_coverage']['gaps']) == {'W75', 'W76', 'W77'}, 'TLS gaps')
    for key, row in docs['thread_template']['result']['rows'].items():
        pinned(dict(path=D / row['certificate'], sha256=row['sha256']))
    capture = docs['capture_overlap']
    for run in capture['runs']:
        data = pinned(run['report'])['flight_capture_cpu_storage']
        require(data['verified_receipts'] == 8 and data['file_open_refusal_recovered']
                and data['codec_refusal_retried'] and not data['after_shutdown']['current']['live_output_files'],
                'capture files')
    mapping = {}
    groups = docs['provider_window']['result']['groups']
    for group, keys in io['result']['groups'].items():
        require(keys == list(groups[group]['evidence']), group)
        for key in keys:
            pinned(io['result']['links'][key])
        for case in groups[group]['ids']:
            require(case not in mapping, case)
            mapping[case] = dict(group=group, evidence=keys)
    require(sorted(mapping) == spec['cases'] and len(mapping) == 83, 'coverage')
    for case, row in mapping.items():
        i = int(case[1:])
        if i <= 12:
            proof = ['thread_join']
        elif i <= 15 or 21 <= i <= 37:
            proof = ['callback_join']
        elif i <= 20:
            proof = ['io_retirement', 'queue_limits']
        elif 38 <= i <= 50 or 59 <= i <= 71:
            proof = ['visual_events', 'graphics_exit']
        elif i in (51, 53, 78, 80, 81):
            proof = ['io_retirement', 'capture_overlap', 'thread_join']
        elif i == 52:
            proof = ['visual_events', 'loader_counts']
        elif i in (54, 55, 56, 57, 75, 76, 77):
            proof = ['thread_join', 'desktop_thread', 'diagnostic_thread', 'watchdog_exit',
                     'fluid_owner', 'sky_owner']
        elif i in (58, 79):
            proof = ['w58_detach', 'graphics_exit']
        elif i >= 82:
            proof = ['graphics_exit']
        else:
            proof = ['phase', 'graphics_exit', 'watchdog_exit']
        row['engine_checks'] = proof
        if 51 <= i <= 58 or 72 <= i <= 81:
            row['platform_review'] = ['V12', 'V13', 'V14']
    print(json.dumps(dict(mapping=mapping, registered=sorted(seen), replayed=spec['rerun'],
                          preserved=['W58 FAIL', 'W75-W77 INCOMPLETE', 'native motion FAIL'])))


if __name__ == '__main__':
    main()
