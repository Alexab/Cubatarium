"""Compare current queue inputs with accepted engine evidence and fresh Release runs."""
from a09_queue_limits import D, check, verify, read
import json
import re


def generation(r):
    j = r['joint']
    check(j['active'] == j['queued_after'] == r['requests'] == 1024 and
          j['queued'] + j['ready'] == j['active'] and
          all(j[k] for k in ('installed', 'paused', 'readmitted', 'refused', 'resumed', 'retired')),
          'generation pressure')
    check((j['seed_after'], j['shore_after'], j['face_after']) == (3, 3, 1)
          and r['ingress']['status'] == 'PASS', 'seed, shore and face queues')


def main():
    spec = read(D / 'S4_02_A10_QUEUE_RECHECK_2026_12_15.json')
    b = D.parents[1] / spec['artifacts']
    prior = read(verify(spec['prior']))
    verify(prior['reader'])
    check(read(b / '2.log') == prior['result'], 'prior controls')
    log = (b / '1.log').read_text(errors='replace')
    check(len(set(spec['tests'])) == 16 and '100% tests passed, 0 tests failed out of 16' in log
          and all(re.search(r'Test\s+#\d+:\s+' + re.escape(t) + r'\s+\.+\s+Passed', log)
                  for t in spec['tests']), 'fresh Release')
    steps = read(D / 'ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json')['steps']
    groups = read(verify(steps[8]['limit_join']['receipt']))['result']['groups']
    check(len(groups) == 9 and groups['Q04']['prior_disposition'] == 'REUSE', 'groups')
    cards = {c['id']: read(verify(c['closure_receipt'])) for c in steps[4:8]}
    rows = read(D / 'S4_02_QUEUE_OUTCOME_LEDGER_2026_11_21.json')['source_limits']
    check(len(rows) == len(spec['sources']) == 13, 'count')
    mapping = []
    for row, link in zip(rows, spec['sources']):
        check(verify(link) == (D.parents[1] / row['source']).resolve(), row['source'])
        routes = {}
        for queue in row['queues']:
            group, = [g for g in groups if queue in g.split('_')]
            card = groups[group]['card']
            check(set(groups[group]['rows']) <= {r['id'] for r in cards[card]['mapping']}, group)
            routes[group] = card
        mapping.append(dict(source=row['source'], routes=routes))
    check({g for m in mapping for g in m['routes']} == set(groups), 'coverage')
    gen = cards['A08']['result']
    generation(gen)
    for fn, arg in [(generation, dict(gen, joint=dict(gen['joint'], retired=False))),
                    (verify, dict(spec['sources'][0], sha256='0'*64))]:
        try:
            fn(arg)
        except ValueError:
            continue
        raise RuntimeError('control accepted')
    print(json.dumps(dict(mapping=mapping, reused='Q04', release=16, controls=2, joint=gen['joint'])))


if __name__ == '__main__':
    main()
