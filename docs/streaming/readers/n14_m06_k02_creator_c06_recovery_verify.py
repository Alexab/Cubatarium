"""C06/J01 actual cooperative result recovery, exact production projection."""
import copy
import hashlib
import json
import sys
from pathlib import Path

R = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(R / 'tools'))
from engine_build_provenance import source_snapshot, validate_record
BASE = R / 'build/desktop-msvc/s4-blockmerge-source'
O = BASE / 'n14-m06-k02-creator-c06-baseline-r1'
B = BASE / 'n14-m06-k02-creator-c06-recovery-r1'
refs = {}

def ref(path):
    path = Path(path); data = path.read_bytes()
    value = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
    refs[str(path)] = value
    return value

def read(path):
    ref(path)
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))

def exact(value):
    assert ref(value['path']) == value, value['path']

def checks(raw, corrected):
    assert raw['status'] == ('PASS_COOPERATIVE_RESULT_RECOVERY_ONLY_CONTEXT_OPEN' if corrected else 'OBSERVED_COOPERATIVE_SELECTED_RESULT_LOSS')
    assert [v['failure_at'] for v in raw['cases']] == [1, 2]
    for row in raw['cases']:
        expected = 3 - row['failure_at']
        assert row['expected_retained'] == row['inflight_after'] == expected
        assert row['actual_refusal'] and row['ordinary_recovery_allocations'] == 0
        assert row['earlier_committed'] == row['failure_at'] - 1
        assert row['same_results_preserved'] == corrected
        for key in ['ready_after', 'physical_after', 'same_result_identities']:
            assert row[key] == (expected if corrected else 0), key
        if corrected:
            assert row['same_original_outputs_retry'] and row['original_leases_retired']
            assert row['new_successor_inflight'] == 2

def restore_projection(current):
    start = current.index('  auto ready = ParallelGen->Completed.DrainUpTo(static_cast<std::size_t>(budget) * 2);')
    end = current.index('  int scheduled = 0;', start)
    text = current[start:end]
    assert text.count('++acknowledged;') == 3
    assert 'ParallelGen->Completed.PushRange(ready.data() + acknowledged, ready.size() - acknowledged);' in text
    assert '\n    throw;\n' in text
    begin = text.index('    for (ChunkPopulateResult &result : ready)\n') + len('    for (ChunkPopulateResult &result : ready)\n')
    finish = text.index('  }\n  catch (...)', begin)
    body = text[begin:finish].splitlines()
    original_body = '\n'.join(line[2:] for line in body if '++acknowledged;' not in line)+'\n\n'
    old_head = '  for (ChunkPopulateResult &result :\n       ParallelGen->Completed.DrainUpTo(static_cast<std::size_t>(budget) * 2))\n'
    return current[:start] + old_head + original_body + current[end:]

def main():
    assert not (B / 'verification.json').exists()
    source = source_snapshot(R)
    assert read(B / 'registration.json')['source'] == source
    before = read(O / 'registration.json')['source']
    delta = sorted(k for k in set(source['files']) | set(before['files'])
                   if source['files'].get(k) != before['files'].get(k))
    assert delta == ['src/World/Core/WorldCooperativeOps.cpp'], delta
    file = 'src/World/Core/WorldCooperativeOps.cpp'
    ref(R / file); ref(O / 'preimages' / file)
    assert restore_projection((R / file).read_text()) == (O / 'preimages' / file).read_text()
    for directory in [O, B]:
        summary = read(directory / 'summary.json'); exact(summary['executable']); exact(summary['registration'])
        out = read(directory / 'build/outcome.json')
        assert out['exit_code'] == 0 and not out['timeout']
        exact(out['stdout']); exact(out['stderr'])
        for row in summary['rows']:
            exact(row['raw']); exact(row['outcome'])
            raw = read(Path(row['raw']['path'])); outcome = read(Path(row['outcome']['path']))
            assert outcome['exit_code'] == 0 and not outcome['timeout']
            exact(outcome['stdout']); exact(outcome['stderr'])
            if row['id'] != 'recovery':
                assert raw['status'].startswith('PASS'), row['id']
    old = read(O / 'recovery/raw.json'); now = read(B / 'recovery/raw.json')
    checks(old, False); checks(now, True)
    assert [r['id'] for r in read(B / 'summary.json')['rows']] == ['recovery', 'original-worker', 'original-handoff', 'original-lifecycle']
    contract = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C06_J01_RECOVERY_CONTRACT_2026_12_12.json')
    exact(contract['baseline'])
    for path in ['src/World/Core/CooperativeParallelGenState.h', 'src/Core/Jobs/JobThreadPool.h',
                 'src/World/Chunks/GenerationColumnSourcePublication.h',
                 'src/Test/TerrainCreatorCooperativeRecoveryFixture.h']:
        ref(R / path)
    state = (R / 'src/World/Core/CooperativeParallelGenState.h').read_text()
    assert 'Completed.ReserveStorage(GenerationColumnSourceBank::Capacity);' in state
    capacity = (R / 'src/World/Chunks/GenerationColumnSourcePublication.h').read_text()
    assert 'Capacity=8' in capacity.replace(' ', '')
    value = read(B / 'canonical-summary.json')
    for item in value.values():
        exact(item)
    validate_record(read(B / 'release-provenance.json'), source, R / 'bin/Cubatarium.exe')
    assert ref(B / 'tested-Cubatarium.exe')['sha256'] == ref(R / 'bin/Cubatarium.exe')['sha256']
    mutations = 0
    for index in range(2):
        for key in ['ready_after', 'physical_after', 'inflight_after', 'same_result_identities',
                    'ordinary_recovery_allocations', 'earlier_committed', 'same_results_preserved',
                    'same_original_outputs_retry', 'original_leases_retired']:
            changed = copy.deepcopy(now); value = changed['cases'][index][key]
            changed['cases'][index][key] = not value if type(value) is bool else value + 1
            try:
                checks(changed, True)
            except AssertionError:
                mutations += 1
            else:
                raise AssertionError(('reader accepted mutation', index, key))
    ref(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C06_EXECUTION_CONTRACT_2026_12_12.json'); ref(__file__)
    result = dict(status='PASS_C06_J01_COOPERATIVE_SELECTED_RESULT_RECOVERY_ONLY',
                  source_sha256=source['sha256'], references=list(refs.values()), baseline=old,
                  actual_cases=now['cases'], production_delta=delta,
                  original_production_body_restored_exactly=True, reader_mutations_rejected=mutations,
                  new_fixed_fields=0, new_queues=0, new_quotas=0,
                  new_automatic_cursor_value_bytes=8, compiler_stack_frame_or_peak_claimed=False,
                  C06_cases_complete=1, C06_cases_total=8, C06_complete=False,
                  context_phases_complete=5, context_phases_total=8,
                  K02_complete=False, M06_complete=False, full_S0_S6_complete=False)
    (B / 'verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(result['status'], 'references', len(refs), 'reader controls', mutations)

if __name__ == '__main__':
    main()
