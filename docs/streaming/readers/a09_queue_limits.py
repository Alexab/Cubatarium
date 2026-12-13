"""Verify the frozen S4.02 queue limits without inferring capacity from frame budgets."""
from collections import Counter
import copy
import hashlib
import json
from pathlib import Path
import re
import subprocess

D = Path(__file__).resolve().parents[1]


def read(path):
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))


def check(ok, label):
    if not ok:
        raise ValueError(label)


def verify(link):
    p = Path(link['path'])
    check(hashlib.sha256(p.read_bytes()).hexdigest() == link['sha256'], p)
    return p


def check_rows(r, parents):
    a, m, io, gen = r
    n = a['native']
    check(a['record_bytes'] == 304 * (a['record_example'] + 1), 'record backing')
    check(n['capacity'] == dict(actual_current_successor=True, automatic_readmission=True,
                                limit=1024, refused_intent_retained=True), 'Q01')
    retained = n['retained']
    check(retained['pressure_keys'] == retained['builds'] == 257 and retained['dirty'] == 0
          and retained['retry_raa'] and n['lease']['outside_successor_published'], 'Q02')
    pool = parents['q05_pool']
    check(m['capture'] == 512 and m['pool'] == pool['pool_pending'] == 256
          and m['work'] == pool['shared_work'] == 8 and m['limits'] == pool['limits_MiB'] == [96, 128, 256]
          and pool['cooperative']['physical_limit'] == 8 and len(pool['legacy_sites']) == 13, 'Q03_Q05')
    check(m['retry'] == 1024 and all(v > 0 for v in m['completed']), 'Q04')
    gpu = parents['q06_gpu']
    pack = m['packed']
    check(pack == gpu['sizes'][1] and pack['slots'] == 2048 and pack['ring'] == 8
          and pack['exact'] and pack['retired'] and pack['readback'] and pack['pool']
          and gpu['cancel'] and gpu['replacement'] and gpu['old_new'], 'Q06')
    held = io['relight_held']
    q = parents['q08_async']
    check(held['blocked'] == 3 and held['resumed_mask'] == 7 and held['terminal_slots'] == 0
          and all(q['pressure'][k] for k in ('original_retained', 'refunded', 'delivered'))
          and q['retirement']['reset'] and q['retirement']['bounded'], 'Q08')
    rev = io['revision']
    check(io['io_limits'] == parents['q10_delivery']['limits'] == [256, 256, 1, 1]
          and all(x['retired'] == [0]*4 for x in pool['io']) and len(pool['io']) == 2
          and rev['dirty_after_old'] and not rev['dirty_after_current']
          and not any(rev['terminal'][k] for k in ('batches', 'markers', 'receipts', 'physical_writes')), 'Q10')
    check(gen['requests'] == 1024 and gen['ready'] == 8 and gen['physical_extent']['contained'], 'Q09')


def main():
    spec = read(D / 'S4_02_A09_QUEUE_LIMITS_2026_12_13.json')
    verify(spec['prior'])
    ledger = read(D / 'S4_02_QUEUE_OUTCOME_LEDGER_2026_11_21.json')
    sources = [verify(x) for x in spec['sources']]
    check(len(sources) == 13 and sources == [Path(x['source']).resolve() for x in ledger['source_limits']], 'sources')
    headers = {p.name: p.read_text(encoding='utf-8-sig') for p in sources}
    for name, tokens in {
        'MeshCaptureStore.h': ['kMaxRetainedEntries = 512'],
        'JobThreadPool.h': ['kDefaultMaxPendingJobsPerPool = 256'],
        'GpuMeshPipeline.h': ['kDefaultMaxSlots = 2048'],
        'PipelineAdmission.h': ['SnapshotCap{96 * 1024 * 1024}', 'ResultCap{128 * 1024 * 1024}', 'GpuCap{256 * 1024 * 1024}'],
        'AsyncChunkIO.h': ['kMaxOutstandingLoads = 256', 'kMaxOutstandingWrites = 256',
                           'kMaxOutstandingFlagSaves = 1', 'kMaxOutstandingIndexWarmups = 1'],
    }.items():
        check(all(t in headers[name] for t in tokens), name)
    reports, parents = [], {}
    for card in read(D / 'ENGINE_REMEDIATION_REMAINING_PLAN_2026_12_03.json')['steps'][4:8]:
        report = read(verify(card['closure_receipt']))
        v = read(verify(report['verification']))
        check(v['status'].startswith('PASS') and v['mapping'] == report['mapping']
              and v['result'] == report['result'] and card['status'] == 'COMPLETE', card['id'])
        reports.append(v['result'])
        if card['id'] in ('A06', 'A07'):
            for key, link in v['parents'].items():
                parents[key] = read(verify(link['receipt']))['result']
                verify(link['witness'])
    check_rows(reports, parents)
    sites = Counter()
    paths = subprocess.check_output(['git', 'ls-files', '--', 'src/*.cpp', 'src/*.h', 'src/*.hpp', 'src/*.inl', 'src/*.cc'], text=True)
    for path in paths.splitlines():
        if path.startswith(('src/Test/', 'src/ThirdParty/')):
            continue
        content = Path(path).read_text(encoding='utf-8-sig', errors='replace')
        for match in re.finditer(r'\b(\w*[Pp]ool)\s*(?:\.|->)\s*(EnqueueBatch|Enqueue)\s*\(', content):
            sites[path, match[1], match[2]] += 1
    check(sites == Counter((p, pool, op) for p, _, pool, op in parents['q05_pool']['legacy_sites']), 'legacy callers')
    for section, key, value in [(1, 'capture', 513), (2, 'relight_held', {'terminal_slots': 1}),
                                (2, 'revision', {'dirty_after_old': False})]:
        bad = copy.deepcopy(reports)
        if isinstance(value, dict):
            bad[section][key].update(value)
        else:
            bad[section][key] = value
        try:
            check_rows(bad, parents)
        except ValueError:
            continue
        raise RuntimeError(key)
    folder = Path(spec['artifacts'][0])
    dirty = read(folder / 'dirty.json')
    digest = hashlib.sha256((folder / 'dirty.json').read_bytes()).hexdigest().upper()
    check(dirty['failures'] == 0 and dirty['status'].startswith('PASS_SCOPED')
          and (folder / 'refusal.log').read_text().strip() == 'exit=2 unchanged=' + digest, 'dirty output')
    log = (Path(spec['artifacts'][0]) / '1.log').read_bytes().replace(b'\0', b'').decode(errors='replace')
    check('100% tests passed, 0 tests failed out of 16' in log, 'Release')
    for test in spec['tests']:
        check(re.search(r'Test\s+#\d+:\s+' + test + r'\s+\.+\s+Passed', log), test)
    print(json.dumps(dict(sources=len(sources), parents=len(parents), legacy_calls=sum(sites.values()),
                          negative_controls=3, release=len(spec['tests']), groups=spec['cases'])))


if __name__ == '__main__':
    main()
