"""Verify S4.02 engine outcomes on the frozen A11 Release checkout."""
import json
import subprocess
import xml.etree.ElementTree as ET
from pathlib import Path
from a09_queue_limits import D, read, check, verify


def retirement(r):
    check(r['status'] == 'PASS' and r['context_released'] and len(r['owners']) == 6 and
          all(o['present_before'] and o['retired_before_context'] for o in r['owners'].values()), 'owners')
    for k in ('buffers_after', 'images_after'):
        x = r[k]
        check(not x['logical_bytes'] and not x['failed_queries'] and not x['overflow'], k)
    v = r['visual_loader_concurrency']
    check(v['peak'] <= 4 and len(v['loaders']) == 4 and all(
        not t['active'] and t['attempts'] == t['completed'] for t in v['loaders'].values()), 'loaders')


def arrival(r):
    m = r['terrain_arrival_fluid_maps']
    disk = r['fluid_partial_disk_arrival']
    check(len(m) == 3 and {x['path'] for x in m} == {0, 1, 2} and all(
        x['invalidated_before_publication'] and x['actual_surface_current'] and x['cy'] < 0 and
        x['scan_backend'] == 'desktop_cpu_packed_scan' for x in m) and disk['invalidated_before_finalize']
        and not disk['premature_render_ready'] and disk['still_pending'] and disk['final_surface_current'], 'fluid')


def credit(io):
    check(io['status'] == 'PASS' and io['retired_credit_counters'] == 8 and
          io['cancelled_pending_retired'] and io['returned_owner_retired'] and
          io['normal_shutdown_drained'] and io['receipt_queue_capacity_refused']
          and not io['drained']['active'] and not any(io['drained']['queued'])
          and not any(io['drained']['completed']), 'io')


def main():
    s = read(D / 'S4_02_A11_JOINT_RELEASE_2026_12_16.json')
    b = Path(s['artifacts'])
    check(read(verify(s['handoff']))['gates']['A11'] == s['criteria'], 'handoff')
    reports = {k: read(verify(v)) for k, v in s['inputs'].items()}
    check(len(reports) == 10 and all(r['status'].startswith('PASS') for r in reports.values()), 'inputs')
    for key, r in reports.items():
        w = r.get('required_postcommit_witness')
        if w:
            check(read(w['path'])['status'] == w['status'], key)
        if key in ['A03', 'A04', 'A05', 'A06', 'A07', 'A08']:
            v = read(verify(r['verification']))
            check(v['status'].startswith('PASS') and v['result'] == r['result'], key)
    check(reports['A01']['coverage'] == reports['A01']['all_coverage'] == 255 and
          reports['A02']['family_mask'] == 511 and len(reports['A03']['result']['mapping']) == 18 and
          set(reports['A04']['result']['checks']) == {'lease','reapply'}, 'C05/C06')
    check(len(reports['A05']['mapping']) == 32 and reports['A08']['result']['joint']['retired'], 'E11')
    check(len(reports['A09']['result']['mapping']) == 83 and reports['A09']['A09_complete'], 'E12')
    a10 = reports['A10']
    check(a10['A10_complete'] and json.loads(subprocess.check_output(
        ['python','-B',str(verify(a10['reader']))], timeout=120)) == a10['result'], 'A10')
    limits = a10['result']['dispositions']
    check(len(limits) == 9 and limits['LIMIT-C1.Q04'] == 'REUSE' and
          [x['source'] for x in s['source_limits']] == [x['source'] for x in a10['result']['queue']], 'sources')
    mapped = {x['id']: (k,x) for k in ('A06','A07','A08') for x in reports[k]['mapping']}
    results = {}
    for row in s['rows']:
        key = row['id']
        if key == 'LIMIT-C1':
            check({x['id']:x['status'] for x in row['subcases']} == limits, key)
            results[key] = dict(verdict='PASS', owner='A10')
            continue
        p = Path(row['evidence'])
        if key in mapped:
            owner, binding = mapped[key]
            check(binding['verdict'] == ('INAPPLICABLE' if key == 'Q03-N1' else 'PASS'), key)
            if key != 'Q03-N1':
                for record in binding['records']:
                    verify(record['original'])
        else:
            check(key.startswith(('Q01-', 'Q02-', 'Q07-')), key)
            owner = 'S3 + relight Release' if key == 'Q07-R1' else 'A05'
        if key == 'Q03-N1':
            code = p.read_text()
            macro = 'CUBATARIUM_CAPTURE_WORKER_FIXTURE'
            check('#if defined(' + macro + ')' in code and '#else\n  static constexpr bool kWorkerCaptureEnabled = false;' in code
                  and macro not in (b.parent/'Cubatarium.vcxproj').read_text(encoding='utf-8-sig'), key)
            results[key] = dict(verdict='INAPPLICABLE', owner=owner, gate=macro)
            continue
        evidence = read(p)
        check(row['status'] == 'REUSE' and evidence['status'].startswith(('PASS','SCOPED_PASS','COMPLETE')), key)
        if key == 'Q09-R1':
            fluid = evidence
            arrival(fluid)
        if key == 'Q07-R1':
            check(evidence['all_probe_cases_pass'] and evidence['native_case']['exact_spec_retained']
                  and evidence['native_case']['replacement_retires_debt'], key)
        results[key] = dict(verdict='REUSE', owner=owner, evidence=evidence['status'])
    check(len(results) == 31, 'ledger')
    test = ET.parse(b/'tests.xml').getroot()
    check(len(test) == 88 and set(s['tests']) == {x.get('name') for x in test}
          and all(x.get('status') == 'run' and x.find('failure') is None and x.find('skipped') is None for x in test)
          and all(test.get(k)=='0' for k in ('failures','skipped','disabled')), 'Release tests')
    for i in range(7):
        run = read(b/f'{i}.json')
        check(run['config_restored'] and run['code'] == (0 if i < 5 else 2), i)
    io = read(b/'async_io_storage_test.json')
    credit(io)
    app = read(b/'application_operation_storage_test.json')
    check(app['status']=='PASS' and app['flight_capture_cpu_storage']['verified_receipts']==8
          and app['compute_gpu_storage']['retired_compute_names']==7 and
          app['visual_loader_construction']['admission']['retired'], 'application')
    proof = read(b/'release-provenance.json')
    check(proof['config']=='Release' and proof['git_sha']==s['head'] and
          subprocess.check_output(['git','rev-parse',s['head']+':src'],text=True).strip()==s['tree'], 'source')
    for p,digest in proof['source']['files'].items():
        verify(dict(path=p,sha256=digest))
    native = {}
    for name in ('startup','gui'):
        smoke = read(b/name/'smoke-verdict.json')
        comp = {k:v['status'] for k,v in smoke['components'].items()}
        check(smoke['status']=='UNTESTED' and all(v in ('PASS','UNTESTED') for v in comp.values()) and
              all(comp[k]=='PASS' for k in ('runtime','startup','observation','normal_shutdown','build_provenance')), name)
        native[name] = comp
        end = read(b/name/'desktop-normal-shutdown.json')
        retirement(end)
    gen = read(b/'startup/generation-shutdown.json')
    check(native['startup']['generation_shutdown']=='PASS' and all(gen[k][x] for k in ('direct','runner')
          for x in ('queued_cancelled','owners_retired','no_publication','retired_after_release')), 'generation')
    lab = read(b/'lab.json')
    check(lab['passed'] and lab['storage_window']['single_context'] and lab['storage_window']['passed']
          and lab['pairs_passed'] and lab['studio_passed'] and lab['actual_viewmodel']['status']=='PASS', 'lab')
    for fn, value in [(credit,dict(io,retired_credit_counters=7)),(retirement,dict(end,context_released=False)),
                      (arrival,dict(fluid,terrain_arrival_fluid_maps=[]))]:
        try:
            fn(value)
        except ValueError:
            continue
        raise RuntimeError(fn.__name__)
    print(json.dumps(dict(rows=results, limits=limits, tests=len(test), native=native, controls=3,
                          sources=len(proof['source']['files']), preserved=a10['result']['preserved'])))


if __name__ == '__main__':
    main()
