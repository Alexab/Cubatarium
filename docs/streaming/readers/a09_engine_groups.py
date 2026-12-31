"""Link scoped W receipts. This check does not grant aggregate acceptance."""
import hashlib
import json
from pathlib import Path
import subprocess

D = Path(__file__).resolve().parents[1]


def read(p):
    return json.loads(Path(p).read_bytes())


def check(ok, label):
    if not ok:
        raise ValueError(label)


def verified(link):
    p = Path(link['path'])
    check(hashlib.sha256(p.read_bytes()).hexdigest() == link['sha256'], p)
    return read(p)


def retired(report):
    drained = report['drained']
    return (report.get('retired_credit_counters') == 8 and drained['shared_blocks'] == 4
            and not drained['shared_aliases'] and not drained['active']
            and not any(drained['queued'] + drained['completed']))


def main():
    spec = read(D / 'S4_02_A09_ENGINE_GROUPS_2026_12_13.json')
    card = read(D / 'ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json')['steps'][8]
    groups = verified(card['provider_window']['receipt'])['result']['groups']
    ids = [w for g in groups.values() for w in g['ids']]
    check(sorted(ids) == spec['cases'] == card['case_ids'] == [f'W{i:02}' for i in range(1, 84)], 'coverage')
    check(spec['groups'] == {k: list(g['evidence']) for k, g in groups.items()}, 'mapping')
    links, witnesses = {}, {}
    for key in sorted(set(spec['extra']).union(*spec['groups'].values())):
        link = card[key]['receipt']
        r = verified(link)
        check(r['status'] == card[key]['status'], key)
        links[key] = dict(status=r['status'], **link)
        if 'required_postcommit_witness' in r:
            w = read(r['required_postcommit_witness']['path'])
            check(w['status'].startswith('PASS_COMMITTED') and w['receipt']['sha256'] == link['sha256'], key)
            subprocess.run(['git', 'merge-base', '--is-ancestor', w['head'], 'HEAD'], check=True)
            witnesses[key] = w['head']
    folder = Path(verified(spec['io'])['artifacts'])
    io, delivery = [read(folder / f'{mode}.json') for mode in ('io', 'delivery')]
    check(io['status'] == 'PASS_ENGINE_IO_ONLY' and not io['active_worker_storage_complete'], 'scope')
    check(delivery['status'] == 'PASS_Q10_DELIVERY_OVERLAP' and delivery['dispatch']['retired'], 'delivery')
    for report in (io, delivery):
        check(retired(report), 'retirement')
        check(not retired(dict(report, retired_credit_counters=7)), 'retained')
        check(not retired(dict(report, drained=dict(report['drained'], shared_aliases=1))), 'alias')
        check(not retired(dict(report, retired_credit_counters=None)), 'missing')
    print(json.dumps(dict(links=links, witnesses=witnesses, cases=len(ids), controls=6,
                          counters_per_run=8, groups=spec['groups'])))


if __name__ == '__main__':
    main()
