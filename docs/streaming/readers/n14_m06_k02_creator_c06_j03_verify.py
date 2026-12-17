"""Actual cooperative worker payload, lease and same-world context join."""
import copy
import hashlib
import json
import sys
from pathlib import Path

R = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(R / 'tools'))
from engine_build_provenance import source_snapshot, validate_record
from n14_m06_k02_creator_c06_recovery_verify import checks as recovery_checks
from n14_m06_k02_creator_c06_j02_verify import cases as direct_checks
BASE = R / 'build/desktop-msvc/s4-blockmerge-source'
B = BASE / 'n14-m06-k02-creator-c06-j03-r2'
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

def cases(raw):
    assert raw['status'] == 'PASS_COOPERATIVE_WORKER_CREATOR_CONTEXT_ONLY'
    assert [r['id'] for r in raw['cases']] == [f'W{i:02}' for i in range(1, 8)]
    assert all(r['passed'] for r in raw['cases'])
    c = {r['id']: r['detail'] for r in raw['cases']}
    assert c['W01'] == dict(preallocation_witnesses=2, passive_queries=16, ordinary_query_allocations=0, scope_retired=True)
    assert [r['kind'] for r in c['W02']] == [0, 1]
    assert [r['kind'] for r in c['W03']] == [2, 3]
    assert all(r['unsupported_before_creation'] and r['actual_data_retained'] for k in ['W02', 'W03'] for r in c[k])
    assert all(c['W04'].values())
    assert c['W05']['original_output_retained_after_retarget'] and c['W05']['passive_queries'] == 16
    assert c['W06'] == dict(known_before_refusal=True, ordinary_recovery_allocations=0, same_outputs_retry=True, scope_retired=True)
    assert c['W07']['observer_bytes'] == c['W07']['legacy_observer_layout_model_bytes'] == 48
    assert c['W07']['buffer_storage_bytes'] == 4680 and c['W07']['scope_value_bytes'] == 24
    for k, v in dict(state_bytes=40, source_bytes=72, manager_bytes=1056, world_bytes=19744, record_payload_bytes=240).items():
        assert c['W07']['base'][k] == v

def source_checks(code):
    world = code['src/World/Core/WorldCooperativeOps.cpp']
    header = code['src/World/Chunks/ChunkBuffer.h']
    buffer = code['src/World/Chunks/ChunkBuffer.cpp']
    assert 'worker.operation_initialized&&worker.active_operation&&worker.world_bound&&worker.epoch==input.epoch' in world
    assert '!worker.clock.owner_before(input.clock)&&!input.clock.owner_before(worker.clock)' in world
    assert 'lease&&WorkerSources&&lease->owner==WorkerSources&&result.buffer.IsCooperativeGenerationSourceBoundTo(lease,result.coord)' in world
    assert 'input.initialized&&input.active&&input.InputColumnsUpper()&&IsTerrainInputSourceCurrent(world,input)' in world
    assert 'known?TerrainCreationProducerKind::Cooperative:TerrainCreationProducerKind::Unsupported' in world
    assert 'lease&&!lease->Invalidated()&&CooperativeLoan==lease&&Payload&&' in header
    assert 'Payload->SourceObserver.lifetime==lease&&Payload->SourceObserver.cooperative_original&&' in header
    assert 'IsGenerationColumnSourceBoundTo(lease->owner,lease->ticket,coord)' in header
    assert 'Payload->SourceObserver.cooperative_original=true;' in header
    assert 'storage->SourceObserver.cooperative_original=false;' in buffer

def main():
    assert not (B / 'verification.json').exists()
    source = source_snapshot(R); registration = read(B / 'registration.json'); assert registration['source'] == source
    contract = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C06_J03_WORKER_CONTRACT_2026_12_12.json')
    code = {}; originals = {}
    for value in contract['preimages']:
        exact(value)
        path = Path(value['path']); relative = path.relative_to(BASE / 'n14-m06-k02-creator-c06-j03-registration-r1/preimages').as_posix()
        ref(R / relative); code[relative] = (R / relative).read_text(); originals[relative] = path.read_text()
    source_checks(code)
    world = code['src/World/Core/WorldCooperativeOps.cpp']
    a = world.index('      {\n        const auto input=ReadTerrainInputSource(world);')
    b = world.index('      Gen.GenDoneColumns += CHUNK_SIZE * CHUNK_SIZE;', a)
    assert world[:a]+'      result.buffer.ApplyTo(world.BlockWorld);\n'+world[b:] == originals['src/World/Core/WorldCooperativeOps.cpp']
    header = code['src/World/Chunks/ChunkBuffer.h']
    old_binding = '  {CooperativeLoan=lease;if(Payload)Payload->SourceObserver=GenerationColumnSourceObserver(lease);}'
    binding = '  {CooperativeLoan=lease;if(Payload){Payload->SourceObserver=GenerationColumnSourceObserver(lease);Payload->SourceObserver.cooperative_original=true;}}'
    header = header.replace(binding, old_binding, 1)
    a = header.index('  bool IsCooperativeGenerationSourceBoundTo('); b = header.index('  friend class UPipelineChunkPopulator;', a)
    assert header[:a]+header[b:] == originals['src/World/Chunks/ChunkBuffer.h']
    buffer = code['src/World/Chunks/ChunkBuffer.cpp'].replace('if(source->SourceObserver.lifetime){storage->SourceObserver=source->SourceObserver;storage->SourceObserver.cooperative_original=false;}', 'if(source->SourceObserver.lifetime)storage->SourceObserver=source->SourceObserver;', 1)
    assert buffer == originals['src/World/Chunks/ChunkBuffer.cpp']
    observer = code['src/World/Chunks/GenerationColumnSourcePublication.h'].replace('  bool cooperative_original{};\n', '', 1)
    assert observer == originals['src/World/Chunks/GenerationColumnSourcePublication.h']
    prior = read(BASE / 'n14-m06-k02-creator-c06-j02-fixed-r1/registration.json')['source']
    production_delta = sorted(k for k in set(prior['files']) | set(source['files']) if not k.startswith('src/Test/') and prior['files'].get(k) != source['files'].get(k))
    assert production_delta == sorted(code), production_delta
    summary = read(B / 'summary.json'); exact(summary['executable']); exact(summary['registration'])
    assert [r['id'] for r in summary['rows']] == ['worker', 'original-worker', 'direct', 'recovery', 'generation']
    for row in summary['rows']:
        exact(row['raw']); exact(row['outcome'])
        value = read(Path(row['raw']['path'])); outcome = read(Path(row['outcome']['path']))
        assert value['status'].startswith('PASS') and outcome['exit_code'] == 0 and not outcome['timeout']
        exact(outcome['stdout']); exact(outcome['stderr'])
    raw = read(B / 'worker/raw.json'); cases(raw)
    direct_checks(read(B / 'direct/raw.json')); recovery_checks(read(B / 'recovery/raw.json'), True)
    original = read(B / 'original-worker/raw.json'); assert all(original['cases'].values())
    generation = read(B / 'generation/raw.json'); assert all(r['passed'] for r in generation['cases'])
    for label in ['build', 'canonical-build']:
        value = read(B / label / 'outcome.json'); assert value['exit_code'] == 0 and not value['timeout']
        exact(value['stdout']); exact(value['stderr'])
    for value in read(B / 'canonical-summary.json').values():
        exact(value)
    validate_record(read(B / 'release-provenance.json'), source, R / 'bin/Cubatarium.exe')
    assert ref(B / 'tested-Cubatarium.exe')['sha256'] == ref(R / 'bin/Cubatarium.exe')['sha256']
    mutations = 0
    for key, needle in [('src/World/Core/WorldCooperativeOps.cpp', 'worker.operation_initialized&&worker.active_operation&&worker.world_bound&&worker.epoch==input.epoch'),
                        ('src/World/Core/WorldCooperativeOps.cpp', 'lease&&WorkerSources&&lease->owner==WorkerSources&&result.buffer.IsCooperativeGenerationSourceBoundTo(lease,result.coord)'),
                        ('src/World/Chunks/ChunkBuffer.h', 'Payload->SourceObserver.lifetime==lease&&Payload->SourceObserver.cooperative_original&&'),
                        ('src/World/Chunks/ChunkBuffer.h', 'lease&&!lease->Invalidated()&&CooperativeLoan==lease&&Payload&&'),
                        ('src/World/Chunks/ChunkBuffer.cpp', 'storage->SourceObserver.cooperative_original=false;')]:
        changed = dict(code); changed[key] = changed[key].replace(needle, 'true', 1)
        try:
            source_checks(changed)
        except AssertionError:
            mutations += 1
        else:
            raise AssertionError(('reader accepted missing source check', key, needle))
    for index in range(7):
        changed = copy.deepcopy(raw); changed['cases'][index]['passed'] = False
        try:
            cases(changed)
        except AssertionError:
            mutations += 1
        else:
            raise AssertionError(('reader accepted failed case', index))
    layout = next(r['detail'] for r in raw['cases'] if r['id'] == 'W07')
    old_layout = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C05_I07_ACCEPTANCE_2026_12_12.json')
    exact(old_layout['verification'])
    assert layout['buffer_storage_bytes']==old_layout['actual_layout']['buffer_storage_bytes']
    previous_direct = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C06_J02_ACCEPTANCE_2026_12_12.json')
    exact(previous_direct['verification'])
    assert layout['session_bytes']==previous_direct['measured_layout']['session_bytes']
    assert layout['input_source_bytes']==previous_direct['measured_layout']['input_source_bytes']
    addendum = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C06_J03_RETARGET_FIXTURE_ADDENDUM_2026_12_12.json'); exact(addendum['failed_raw'])
    failed = read(Path(addendum['failed_raw']['path'])); assert failed['status']=='FAIL' and failed['exception']=='original ready buffers stay bound across real same-world focus retarget'
    ref(__file__); ref(R / 'src/Test/TerrainCreatorCooperativeWorkerFixture.h')
    result = dict(status='PASS_C06_J03_ACTUAL_WORKER_CREATOR_CONTEXT_ONLY', source_sha256=source['sha256'], references=list(refs.values()),
                  actual_cases=raw['cases'], production_delta=production_delta, original_production_projection_restored=True,
                  measured_layout=layout, observer_legacy_size_is_exact_member_layout_model=True,
                  added_buffer_storage_bytes=0, new_heap_TLS_owners=0, new_queues=0, new_quotas=0,
                  new_nonowning_boolean_fields=1, reader_mutations_rejected=mutations,
                  borrowed_value_extents_bytes=sum(layout[k] for k in ['input_source_bytes', 'worker_source_bytes', 'scope_value_bytes']),
                  compiler_stack_frame_or_peak_claimed=False, C06_cases_complete=3, C06_cases_total=8, C06_complete=False,
                  context_phases_complete=5, context_phases_total=8, K02_complete=False, M06_complete=False, full_S0_S6_complete=False)
    (B / 'verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(result['status'], 'references', len(refs), 'reader controls', mutations)

if __name__ == '__main__':
    main()
