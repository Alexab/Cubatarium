"""Join the existing LIMIT-C1 cases to their accepted engine evidence."""
import copy
import hashlib
import json
from pathlib import Path
import subprocess

D = Path(__file__).resolve().parents[1]
B = D.parents[1] / 'build/desktop-msvc/a09-limit-join-r1'
GROUPS = {'Q01': 5, 'Q02': 5, 'Q03_Q05': 6, 'Q04': 6, 'Q06': 6,
          'Q08': 7, 'Q09': 8, 'Q10': 7, 'Q11_Q12': 8}


def require(ok, label):
    if not ok:
        raise ValueError(label)


def read(path):
    return json.loads(Path(path).read_text(encoding="utf-8-sig"))


def verify(item, data=None):
    if data is None:
        data = Path(item['path']).read_bytes()
    require(hashlib.sha256(data).hexdigest() == item['sha256'], item['path'])


def join(cases, reports):
    require([x['id'] for x in cases] == ['LIMIT-C1.' + g for g in GROUPS], 'coverage')
    a, m, io, gen = reports[4:]
    require(len(a['mapping']) == 32 and a['mapping'][-1]['id'] == 'J32'
            and all(x['status'] == 'PASS' for x in a['mapping'][:-1]), 'A05')
    r = m['result']
    require([r[k] for k in ('capture', 'retry', 'pool', 'work')] == [512, 1024, 256, 8]
            and r['limits'] == [96, 128, 256] and r['packed']['retired'] == 1, 'A06')
    require(io['result']['io_limits'] == [256, 256, 1, 1] and io['result']['world_limit'] == 96, 'A07')
    require(gen['result']['requests'] == 1024 and gen['result']['ready'] == 8, 'A08')
    result = {}
    for case, (group, number) in zip(cases, GROUPS.items()):
        original = case.get('before_limit_join', case['status'])
        require(original == ('REUSE' if group == 'Q04' else 'CHECK'), group)
        if case['status'] != original:
            require(case['status'] == 'PASS', group)
            if number != 8:
                link = case['queue_limits']
                verify(link)
                accepted = read(link['path'])
                require(accepted['status'] == 'PASS_ENGINE_QUEUE_LIMITS_A09_OPEN'
                        and case['id'] in accepted['result']['groups'], group)
        ids = []
        for row in reports[number - 1]['mapping']:
            key = row['id']
            if number == 5 or key.split('-')[0] in group.split('_') or key == case['id']:
                if number != 5:
                    expected = 'INAPPLICABLE' if key == 'Q03-N1' else 'PASS'
                    require(row['verdict'] == expected, key)
                if key == case['id']:
                    require(row['requirement'] == case['required_result'], key)
                ids.append(key)
        require(len(ids) == [32, 32, 3, 7, 3, 3, 3, 3, 4][len(result)], group)
        result[group] = dict(card=f'A{number:02}', rows=ids, prior_disposition=original,
                             explicit_limit_verdict=case['id'] in ids)
    return result


def main():
    plan = read(D / 'ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json')
    ledger = read(D / 'S4_02_QUEUE_OUTCOME_LEDGER_2026_11_21.json')
    cases = ledger['rows'][-1]['subcases']
    contract = read(D / 'S4_02_A09_LIMIT_JOIN_2026_12_13.json')
    reports, heads = [], {}
    for card, item in zip(plan['steps'][:8], contract['inputs'], strict=True):
        name = card['id']
        require(card['status'] == 'COMPLETE' and card['closure_receipt'] == item, name)
        verify(item)
        report = read(item['path'])
        require(report['status'].startswith('PASS'), name)
        reports.append(report)
        if name >= 'A03':
            link = card['required_postcommit_witness']
            w = read(link['path'])
            require(w['status'] == link['status'] and w['clean'] and w[name + '_complete']
                    and w['receipt']['sha256'] == item['sha256'], name)
            subprocess.run(['git', 'merge-base', '--is-ancestor', w['head'], 'HEAD'], check=True)
            heads[name] = w['head']
    records = 0
    for report in reports[5:]:
        for row in report['mapping']:
            for rec in row.get('records', []):
                if row['id'] == 'Q03-N1':
                    src = 'src/Render/Mesh/MeshCaptureWorker.h'
                    old = subprocess.check_output(['git', 'show', heads['A06'] + ':' + src])
                    verify(rec['original'], old.replace(b'\n', b'\r\n'))
                    gate = old.split(b'#if defined(CUBATARIUM_CAPTURE_WORKER_FIXTURE)')[1].split(b'#endif')[0]
                    require(b'kWorkerCaptureEnabled = false;' in gate.split(b'#else')[1]
                            and b'#if defined(CUBATARIUM_CAPTURE_WORKER_FIXTURE)' + gate + b'#endif'
                            in Path(src).read_text().encode(), src)
                else:
                    verify(rec['original'])
                records += 1
    for project in ('Cubatarium', 'decor_mesh_integration_test', 'capture_worker_integration_test'):
        xml = (B.parent / (project + '.vcxproj')).read_text(encoding='utf-8-sig')
        require(('CUBATARIUM_CAPTURE_WORKER_FIXTURE' in xml) == (project == 'capture_worker_integration_test'), project)
    log = (B / '1.log').read_bytes().replace(b'\0', b'')
    require(b'100% tests passed, 0 tests failed out of 4' in log, 'Release')
    result = join(cases, reports)
    for i in range(3):
        altered, data = copy.deepcopy(cases), copy.deepcopy(reports)
        if i == 0:
            altered.pop()
        elif i == 1:
            data[5]['result']['capture'] += 1
        else:
            altered[3]['status'] = 'CHECK'
        try:
            join(altered, data)
        except ValueError:
            continue
        raise RuntimeError(i)
    print(json.dumps(dict(groups=result, witnesses=heads, records=records, controls=3)))


if __name__ == '__main__':
    main()
