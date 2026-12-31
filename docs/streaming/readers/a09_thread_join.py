"""Reconcile catalog thread accounting with current Release lifetime tests."""
import hashlib
import json
from pathlib import Path

D = Path(__file__).resolve().parents[1]


def read(p):
    return json.loads(Path(p).read_bytes())


def checked(link):
    p = Path(link['path'])
    require(hashlib.sha256(p.read_bytes()).hexdigest() == link['sha256'], p)
    return read(p)['result']


def require(ok, label):
    if not ok:
        raise ValueError(label)


def phase(rows):
    start, both, end = (rows[k] for k in ('entry', 'overlap', 'retired'))
    require(start['epoch'] < both['epoch'] < end['epoch'], 'epoch')
    require(all(end[k] == v for k, v in start.items() if k != 'epoch'), 'retirement')
    require(both['registered'] == start['registered'] + 2, 'overlap')
    for row in (start, both, end):
        n = row['registered']
        expected = row['static_once'] + n * row['per_seat_inline']
        require(row['standalone_named'] == expected, 'inline')
        require(row['additional_named_if_E11_caller_included'] == expected - 160, 'reader')
        require(row['expired_weak_upper'] == n * 1336, 'shells')
    return [r['registered'] for r in (start, both, end)]


def main():
    spec = read(D / 'S4_02_A09_THREAD_JOIN_2026_12_15.json')
    cards = read(D / 'ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json')['steps']
    bound = checked(cards[8]['bound']['receipt'])
    a03, a04 = [checked(c['closure_receipt']) for c in cards[2:4]]
    require(bound['bootstrap'] == a03['producer_rows']['roots'] == a03['producer_rows']['forced'], 'A03')
    require(bound['profiles'] == a04['checks']['lease']['profiles'], 'A04')
    seats = {name: phase(rows) for name, rows in bound['phases'].items()}
    require(set(seats) == {'menu', 'in-game'}, 'phases')
    runs = {k: read(cmd[-1]) for k, cmd in spec['commands'].items() if k != 'build'}
    storage = checked(cards[8]['storage']['receipt'])
    normal, stress = runs['worker-threads'], runs['worker-storage']
    engine, names = runs['engine-tls'], runs['name-storage']
    require(engine['thread_exit_live'] == names['thread_exit_live'] == 0, 'exit')
    require(normal['workers'] == stress['workers'] == checked(cards[8]['allocator']['receipt'])['cohort'], 'cohort')
    require(runs['returned-controls']['generation_control_lifetime']['final_credits_zero'], 'credits')
    variants = runs['pipeline-storage']
    require(len(variants['cases']) == storage['pipeline_variants'], 'variants')
    require(variants['layout'] == normal['pipeline_storage_layout'] == stress['pipeline_storage_layout'], 'layout')
    for sample, obs in zip(variants['cases'], variants['ordinary_requests'], strict=True):
        require(sample['cold'] == sample['idle'] and obs['final_live'] == 0 and
                obs['peak'] <= sample['transition_upper'], 'pipeline')
    for ctrl, mode, old in zip(normal['cases'], stress['cases'], storage['phases'], strict=True):
        require(mode['mode'] == ctrl['mode'] == old['mode'], 'mode')
        require(mode['participant_count'] == stress['workers'] + 1 and
                len(mode['storage_rows']) == stress['workers'], 'participants')
        require(ctrl['post_task_additional'] == mode['post_task_additional'], 'post task')
        for row in mode['storage_rows']:
            require(all(row[k] == v for k, v in old['per_worker'].items()), 'worker backing')
            require(row['retired'] and row['replaced'] == (mode['mode'] > 0), 'replacement')
        require(sum(mode[k + '_storage_additional'] for k in ('pipeline', 'name', 'engine'))
                == old['additional_storage'], 'heap')
    for key in ('fixed-directory', 'fixed-banner'):
        log = runs[key]
        require(all(log[k] for k in ('injected', 'restored', 'recovered', 'retired')), key)
        require(not log['retained_after_failure'] and not log['observed']['live'], 'rollback')
    for key, report in runs.items():
        require(report['status'].startswith('PASS'), key)
    for field in ('additional_named_if_E11_caller_included', 'expired_weak_upper'):
        rows = {k: dict(v) for k, v in bound['phases']['menu'].items()}
        rows['overlap'][field] += 160
        try:
            phase(rows)
        except ValueError:
            continue
        raise RuntimeError(field)
    print(json.dumps(dict(seats=seats, workers=stress['workers'], modes=len(stress['cases']),
                          tests=len(runs), variants=len(variants['cases']), negative_controls=2)))


if __name__ == '__main__':
    main()
