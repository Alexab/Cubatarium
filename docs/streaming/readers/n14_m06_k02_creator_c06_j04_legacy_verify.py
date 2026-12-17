"""J04/L02 actual legacy file retry without advancing past an allocation refusal."""
import copy
import hashlib
import json
import sys
from pathlib import Path
R = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(R / 'tools'))
from engine_build_provenance import source_snapshot, validate_record
BASE = R / 'build/desktop-msvc/s4-blockmerge-source'
O = BASE / 'n14-m06-k02-creator-c06-j04-baseline-r1'
B = BASE / 'n14-m06-k02-creator-c06-j04-legacy-r2'
refs = {}

def ref(path):
    path = Path(path); data = path.read_bytes()
    value = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
    refs[str(path)] = value
    return value

def exact(value):
    assert ref(value['path']) == value, value['path']

def read(path):
    ref(path)
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))

def checks(raw):
    assert raw['status'] == 'PASS_COOPERATIVE_LEGACY_FILE_AUTOMATIC_RETRY_ONLY'
    assert raw['invalid_filename_retired']
    assert [(r['format'], r['failure_at']) for r in raw['cases']] == [('binary', 1), ('binary', 2), ('json', 1), ('json', 2)]
    for row in raw['cases']:
        assert row['status'] == 'PASS_LEGACY_FILE_INPUT_RETAINED'
        assert row['actual_allocation_refusal'] and row['current_file_preserved'] and row['same_file_retry'] and row['earlier_data_preserved']
        assert row['candidate_paths_after'] == row['failure_at']
        assert row['candidate_index_after'] == row['files_read_after'] == row['failure_at'] - 1
        assert row['actual_data_after'] == 0 and row['ordinary_recovery_allocations']==0

def main():
    assert not (B / 'verification.json').exists()
    source = source_snapshot(R); assert read(B / 'registration.json')['source'] == source
    old_source = read(O / 'registration.json')['source']
    changed = sorted(k for k in set(source['files']) | set(old_source['files']) if not k.startswith('src/Test/') and source['files'].get(k) != old_source['files'].get(k))
    assert changed == ['src/World/Core/WorldCooperativeOps.cpp']
    for directory in [O, B]:
        summary = read(directory / 'summary.json'); exact(summary['executable']); exact(summary['registration'])
        build = read(directory / 'build/outcome.json'); assert build['exit_code'] == 0 and not build['timeout']; exact(build['stdout']); exact(build['stderr'])
        for row in summary['rows']:
            exact(row['raw']); exact(row['outcome'])
            out = read(Path(row['outcome']['path'])); assert out['exit_code'] == 0 and not out['timeout']; exact(out['stdout']); exact(out['stderr'])
    old = read(O / 'baseline/raw.json'); assert old['status'] == 'OBSERVED_LEGACY_FILE_INPUT_SKIPPED' and old['actual_allocation_refusal']
    assert old['candidate_paths_after'] == old['files_read_after'] == old['actual_data_after'] == 0 and not old['current_file_preserved']
    raw = read(B / 'legacy/raw.json'); checks(raw)
    for label in ['original-input', 'original-io']:
        value = read(B / label / 'raw.json'); assert value['status'].startswith('PASS')
        assert value['source_query_count'] == 8 and value['source_query_requests'] == 0
    file = 'src/World/Core/WorldCooperativeOps.cpp'; ref(R / file); ref(O / 'preimages' / file)
    code = (R / file).read_text()
    added = '  catch (const std::bad_alloc &)\n  {\n    throw;\n  }\n  catch (const std::exception &e)\n  {\n    std::cerr << "Skipping chunk file "'
    prior = '  catch (const std::exception &e)\n  {\n    std::cerr << "Skipping chunk file "'
    assert code.count(added) == 1; restored = code.replace(added, prior, 1)
    added = '    try\n    {\n      LoadOneChunkFile(world, ChunkFiles[ChunkFileIndex]);\n    }\n    catch (const std::bad_alloc &)\n    {\n      // Keep this exact input for the next cooperative tick without\n      // allocating a progress message while the allocation is refused.\n      return;\n    }\n    ++ChunkFileIndex;\n    ++loaded;'
    prior = '    LoadOneChunkFile(world, ChunkFiles[ChunkFileIndex++]);\n    ++loaded;'
    assert restored.count(added) == 1; restored = restored.replace(added, prior, 1)
    assert restored == (O / 'preimages' / file).read_text()
    contract = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C06_J04_LEGACY_RETRY_CONTRACT_2026_12_12.json'); exact(contract['baseline'])
    ref(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C06_J04_DISK_CONTRACT_2026_12_12.json')
    out = read(B / 'canonical-build/outcome.json'); assert out['exit_code'] == 0 and not out['timeout']; exact(out['stdout']); exact(out['stderr'])
    for value in read(B / 'canonical-summary.json').values():
        exact(value)
    validate_record(read(B / 'release-provenance.json'), source, R / 'bin/Cubatarium.exe')
    assert ref(B / 'tested-Cubatarium.exe')['sha256'] == ref(R / 'bin/Cubatarium.exe')['sha256']
    mutations = 0
    for i in range(4):
        for key in ['current_file_preserved', 'same_file_retry', 'earlier_data_preserved', 'candidate_index_after', 'files_read_after', 'ordinary_recovery_allocations']:
            changed = copy.deepcopy(raw); v = changed['cases'][i][key]; changed['cases'][i][key] = not v if type(v) is bool else v+1
            try:
                checks(changed)
            except AssertionError:
                mutations += 1
            else:
                raise AssertionError(('reader accepted mutation', i, key))
    addendum = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C06_J04_LEGACY_NOALLOC_ADDENDUM_2026_12_12.json'); exact(addendum['first_pass']); exact(addendum['first_canonical'])
    ref(__file__); ref(R / 'src/Test/TerrainCreatorCooperativeDiskFixture.h')
    result = dict(status='PASS_C06_J04_L02_AUTOMATIC_LEGACY_RETRY_ONLY', source_sha256=source['sha256'], references=list(refs.values()), baseline=old,
                  actual_cases=raw['cases'], invalid_filename_policy_preserved=True, original_production_projection_restored=True,
                  reader_mutations_rejected=mutations, new_fixed_fields=0, new_heap_TLS_owners=0, new_queues=0, new_quotas=0,
                  J04_cases_complete=1, J04_cases_total=8, J04_complete=False, C06_cases_complete=3, C06_cases_total=8, C06_complete=False,
                  context_phases_complete=5, context_phases_total=8, K02_complete=False, M06_complete=False, full_S0_S6_complete=False)
    (B / 'verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(result['status'], 'references', len(refs), 'reader controls', mutations)

if __name__ == '__main__':
    main()
