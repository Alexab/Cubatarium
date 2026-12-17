"""Whole original K02 coarse-owner source acceptance; parent work stays open."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
DOCS = ROOT / 'docs/streaming'
sys.path.insert(0, str(ROOT / 'tools'))
from engine_build_provenance import source_snapshot, validate_record
from n14_m06_k02_interest_verify import interest
from n14_m06_k02_indexed_verify import indexed
from n14_m06_k02_relight_bound_verify import bound
from n14_m06_k02_creator_c08_five_join_verify import function


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def git(*args):
    return subprocess.check_output(['git', *args], cwd=ROOT, text=True, encoding='utf-8')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    refs = {}

    def reference(path):
        path = path.resolve()
        data = path.read_bytes()
        result = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
        refs[str(path)] = result
        return result

    def checked(entry):
        value = reference(Path(entry['path']))
        assert value['bytes'] == entry['bytes'] and value['sha256'] == entry['sha256']
        return Path(entry['path'])

    records, commits = {}, {}
    for key, name in {
        'Interest': 'S4_02_M06_K02_INTEREST_PROGRESS_2026_12_12.json',
        'GenerationIO': 'S4_02_M06_K02_INDEXED_PROGRESS_2026_12_12.json',
        'Relight': 'S4_02_M06_K02_RELIGHT_BOUND_PROGRESS_2026_12_12.json',
        'Terrain': 'S4_02_M06_K02_CREATOR_C08_ACCEPTANCE_2026_12_12.json',
        'Join': 'S4_02_M06_K02_CREATOR_C08_FIVE_SOURCE_JOIN_ACCEPTANCE_2026_12_12.json',
    }.items():
        path = DOCS / name
        reference(path)
        records[key] = read(path)
        assert records[key]['status'].startswith('PASS')
        commits[key] = git('log', '--diff-filter=A', '--format=%H', '--', path.relative_to(ROOT).as_posix()).splitlines()[-1]
        subprocess.run(['git', 'merge-base', '--is-ancestor', commits[key], 'HEAD'], cwd=ROOT, check=True)
        for field in ['contract', 'verification', 'reader', 'actual_source_control_contract', 'actual_source_control_summary']:
            if field in records[key]:
                checked(records[key][field])
    assert records['Interest']['interest_given_radius_complete']
    assert records['GenerationIO']['generation_component_complete'] and records['GenerationIO']['IO_component_complete']
    assert records['Relight']['relight_numeric_component_complete'] and records['Relight']['actual_source_omission_expected_FAIL'] and records['Relight']['exact_source_restoration_PASS']
    assert records['Terrain']['C08_complete'] and records['Terrain']['whole_terrain_bound_qualified']
    assert set(records['Terrain']['original_cases']) == {'T01', 'T02', 'T03', 'T04', 'T05', 'T06', 'T07', 'T08'}
    join = records['Join']
    final = Path(join['verification']['path']).parent
    verification = read(checked(join['verification']))
    for entry in verification['refs']:
        checked(entry)
    snapshot = source_snapshot(ROOT)
    assert snapshot['sha256'] == verification['source_sha256'] == records['Terrain']['source_sha256']
    assert read(final / 'registration.json')['source'] == snapshot
    interest(read(final / 'interest.json'))
    indexed(read(final / 'indexed.json'))
    bound(read(final / 'relight.json'))
    execution = read(final / 'execution.json')
    assert len(execution['unit_routes']) == 24 and execution['source_frozen']
    for name in execution['unit_routes']:
        assert read(final / (name + '.json'))['status'].startswith('PASS') and read(final / (name + '.outcome.json'))['exit_code'] == 0
    validate_record(read(final / 'release-provenance.json'), snapshot, final / 'tested-Cubatarium.exe')
    assert read(final / 'desktop.outcome.json')['exit_code'] == 0
    exact = []

    def same(key, filename, signatures=None):
        current = (ROOT / filename).read_text(encoding='utf-8-sig')
        old = git('show', commits[key] + ':' + filename)
        if signatures:
            for signature in signatures:
                assert function(current, signature) == function(old, signature), (filename, signature)
        else:
            assert current == old, filename
        reference(ROOT / filename)
        exact.append(dict(component=key, file=filename, signatures=signatures or ['entire file']))

    same('Interest', 'src/World/Streaming/ColumnInterestDomain.h')
    same('Interest', 'src/World/Streaming/ColumnRetentionOwnerSource.h')
    same('GenerationIO', 'src/World/Chunks/ChunkLoadScheduler.h', ['bool CountsComplete() const', 'std::optional<size_t> PendingColumnsUpper() const noexcept'])
    same('GenerationIO', 'src/World/Chunks/ChunkLoadScheduler.cpp', ['bool UChunkLoadScheduler::IsPending('])
    same('GenerationIO', 'src/World/Persistence/TerrainIoInstallSource.h')
    same('GenerationIO', 'src/World/Persistence/WorldPersistence.cpp', ['bool UWorldPersistence::HasTerrainColumnIoOwner(', 'TerrainIoInstallSource UWorldPersistence::ReadTerrainIoInstallSource(', 'bool UWorldPersistence::IsTerrainIoInstallSourceCurrent('])
    same('Relight', 'src/World/Streaming/ColumnRelightProducerSource.h')
    same('Relight', 'src/World/Streaming/WorldStreaming.cpp', ['ColumnRelightProducerSource UWorldStreaming::ReadColumnRelightProducerSource(', 'bool UWorldStreaming::IsColumnRelightProducerSourceCurrent('])
    same('Relight', 'src/World/Core/World.cpp', ['bool UWorld::IsAsyncRelightColumnInFlight(', 'void UWorld::ReleaseInactiveAsyncRelightColumn('])
    contract_path = DOCS / 'S4_02_N14_M06_FINITE_DOMAIN_CONTRACT_2026_12_12.json'
    original = next(row for row in read(contract_path)['cases'] if row['id'] == 'K02')
    reference(contract_path)
    reference(DOCS / 'S4_02_M06_K02_ACCEPTANCE_CONTRACT_2026_12_12.json')
    reference(Path(__file__))
    result = dict(status='PASS_ORIGINAL_K02_FIVE_COARSE_PRODUCER_BOUNDS', source_sha256=snapshot['sha256'], original_gate=original, components={
        'Interest': 'Exact signed/clipped actual focus/radius domain;187615 comparisons,655 domains and overflow controls.',
        'Terrain': 'C08 all8 gates:actual predecessor/admitted R+H+E+G+Qs+Qc before cold writes and retained physical outputs.',
        'Generation': 'Actual configured scheduler state_capacity,not fixed2048 or active-request count;IsPending subset,cap decrease preserves work.',
        'Relight': 'Checked max(shared work cap,retained predecessor credits)+positive completed envelope128+one returned result;generic lossless mode unknown.',
        'IO': 'Checked actual read plan_limit+save batch_limit+save marker_limit;544 in tested profile;actual3 indexed guard owners.'},
        join='Current actual guard invocation binds all5 to same world/service/manager/clock/frame/input and streaming revisions,column/focus/radius;checked sum,missing/stale/foreign/expired/overflow reject;all actual guard bits and real sweep witnessed.',
        selected_receipt_commits=commits, exact_dependency_projections=exact, final_release_routes=execution['unit_routes'], refs=list(refs.values()), K02_complete=True, M06_complete=False, N14_complete=False, A05_complete=False, whole_N_qualified=False, full_S0_S6_complete=False)
    with args.output.open('x', encoding='utf-8') as output:
        json.dump(result, output, ensure_ascii=False, indent=2)
        output.write('\n')
    print(json.dumps(dict(status=result['status'], refs=len(refs), components=len(result['components']), exact_projections=len(exact))))


if __name__ == '__main__':
    main()
