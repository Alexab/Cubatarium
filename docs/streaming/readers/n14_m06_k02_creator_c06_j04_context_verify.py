"""Join all cooperative disk paths, retained input and actual Save Tick recovery."""
import copy
import hashlib
import json
import sys
from pathlib import Path
R = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(R / 'tools'))
from engine_build_provenance import source_snapshot, validate_record
from n14_m06_k02_creator_c06_j04_legacy_verify import checks as legacy_checks
D = R / 'docs/streaming'
BASE = R / 'build/desktop-msvc/s4-blockmerge-source'
B = BASE / 'n14-m06-k02-creator-c06-j04-context-r1'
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
    assert raw['status'] == 'PASS_COOPERATIVE_DISK_CREATOR_CONTEXTS_REQUIRES_JOIN'
    assert [r['id'] for r in raw['cases']] == ['L01', 'L03', 'L04', 'L05', 'L06', 'L07']
    assert all(r['passed'] for r in raw['cases'])
    c = {r['id']: r['detail'] for r in raw['cases']}
    assert [(r['format'], r['decoded_AIR']) for r in c['L01']] == [(0, False), (0, True), (1, False), (1, True)]
    for r in c['L01']:
        assert r['known_before_creation'] and r['ordinary_query_allocations'] == r['AIR_nested_requests'] == 0
        assert r['passive_queries'] == (0 if r['decoded_AIR'] else 8)
    assert [r['known_absence'] for r in c['L03']] == [False, True]
    for r in c['L03']:
        assert r['passive_queries'] == 8 and r['AIR_preallocation_witness'] and r['AIR_nested_requests'] == 0
        assert r['explicit_decoded'] == (not r['known_absence'])
    assert c['L04'] == dict(known_before_refusal=True, ordinary_recovery_allocations=0, same_spatial_row_retry=True, scope_retired=True)
    assert [r['refusal'] for r in c['L05']] == [False, True]
    assert all(all(r[k] for k in ['actual_Save_Tick', 'automatic_recovery', 'player_edit_preserved', 'actual_ingress_declared']) for r in c['L05'])
    assert [r['kind'] for r in c['L06']] == [0, 1, 2, 3, 4, 5]
    assert all(r['unsupported_before_creation'] and r['actual_data_retained'] for r in c['L06'][:-1])
    assert c['L06'][-1]['invalid_profile_rejected'] and c['L06'][-1]['ordinary_query_allocations'] == 0
    layout = c['L07']; assert (layout['input_source_bytes'], layout['read_source_bytes'], layout['ingress_source_bytes'], layout['scope_value_bytes'], layout['session_bytes']) == (168, 256, 120, 24, 1280)
    for key, value in dict(state_bytes=40, source_bytes=72, manager_bytes=1056, world_bytes=19744, record_payload_bytes=240).items():
        assert layout['base'][key] == value

def source_checks(code):
    assert '!input.initialized||!input.active||!input.InputColumnsUpper()' in code
    assert '!IsTerrainInputSourceCurrent(world,input)||folder!=world.GetWorldFolderPath()' in code
    assert '!world.Persistence->IsTerrainReadAdmissionSourceBound(world,read)' in code
    assert 'settings.MinHeight>settings.MaxHeight' in code and 'TerrainSliceInstallDomain::Addressable' in code
    assert 'column&&world.BlockWorld.GetChunkManager().HasUnresolvedTerrainColumnRead(coord)&&streamer&&' in code
    assert 'ingress.Complete()&&ingress.owner==streamer&&ingress.manager==&world.BlockWorld.GetChunkManager()' in code
    assert 'Input.LegacyKnown&&ChunkFileIndex<ChunkFiles.size()&&ChunkFiles[ChunkFileIndex]==path' in code
    assert 'Input.SpatialPlan&&Input.SpatialRectangle.Contains(ground.x,ground.z)' in code
    assert 'Kind==WorldCoopKind::Save&&CurrentPhase==Phase::Init&&world.BlockWorld.GetChunkManager().GetUnresolvedTerrainColumnRead()' in code

def projection(code):
    a = code.index('bool UWorldCooperativeSession::IsCooperativeDiskInputCurrent(')
    b = code.index('bool UWorldCooperativeSession::LoadOneChunkFile(', a)
    code = code[:a] + code[b:]
    a = code.index('    const int placed = [&]'); b = code.index('    if (placed >= 0)', a)
    code = code[:a] + '    const int placed = world.GetChunkStorage().LoadChunk(\n        glm::ivec3(cx, cy, cz), world.BlockWorld, FolderPath,\n        *world.BlockRegistry);\n' + code[b:]
    a = code.index('catch (const std::bad_alloc &error)\n'); b = code.index('catch (const std::exception &error)', a)
    code = code[:a] + code[b:]
    a = code.index('        if(world.Streaming&&world.Streaming->GetStreamer())world.Streaming->GetStreamer()->RecordTerrainIngress(')
    b = code.index('      }\n      else if (world.Persistence)', a)
    code = code[:a] + '        world.GetChunkStorage().LoadTerrainColumn(\n            *blocked, world.BlockWorld, world.GetWorldFolderPath(),\n            *world.BlockRegistry, world.ProceduralTemplate.MaxHeight,\n            world.ProceduralTemplate.MinHeight);\n' + code[b:]
    a = code.index('      int loaded_slices;\n'); b = code.index('      bool preserved_incomplete_column', a)
    return code[:a] + '      const int loaded_slices = world.GetChunkStorage().LoadTerrainColumn(\n          ground, world.BlockWorld, FolderPath, *world.BlockRegistry,\n          world.ProceduralTemplate.MaxHeight,\n          world.ProceduralTemplate.MinHeight);\n' + code[b:]

def main():
    assert not (B / 'verification.json').exists()
    source = source_snapshot(R); assert read(B / 'registration.json')['source'] == source
    execution = read(D / 'S4_02_M06_K02_CREATOR_C06_J04_CONTEXT_EXECUTION_2026_12_12.json')
    originals = {}
    for value in execution['preimages']:
        exact(value); path = Path(value['path']); originals[path.name] = path.read_text()
    file = R / 'src/World/Core/WorldCooperativeOps.cpp'; ref(file); code = file.read_text(); source_checks(code)
    assert projection(code) == originals['WorldCooperativeOps.cpp']
    header = R / 'src/World/Core/WorldCooperativeOps.h'; ref(header)
    added = '  bool IsCooperativeDiskInputCurrent(const UWorld &world,glm::ivec3 coord,const std::string &folder,bool declared,bool column) const;\n'
    assert header.read_text().replace(added, '', 1) == originals['WorldCooperativeOps.h']
    prior = read(BASE / 'n14-m06-k02-creator-c06-j04-legacy-r2/registration.json')['source']
    production_delta = sorted(k for k in set(source['files']) | set(prior['files']) if not k.startswith('src/Test/') and source['files'].get(k) != prior['files'].get(k))
    assert production_delta == ['src/World/Core/WorldCooperativeOps.cpp', 'src/World/Core/WorldCooperativeOps.h']
    summary = read(B / 'summary.json'); exact(summary['executable']); exact(summary['registration'])
    assert [r['id'] for r in summary['rows']] == ['contexts', 'legacy', 'original-input', 'original-io', 'sync', 'async']
    for row in summary['rows']:
        exact(row['raw']); exact(row['outcome']); out = read(Path(row['outcome']['path']))
        assert out['exit_code'] == 0 and not out['timeout']; exact(out['stdout']); exact(out['stderr'])
        assert read(Path(row['raw']['path']))['status'].startswith('PASS')
    raw = read(B / 'contexts/raw.json'); cases(raw); legacy_checks(read(B / 'legacy/raw.json'))
    for label in ['sync', 'async']:
        value = read(B / label / 'raw.json'); assert len(value['cases']) == 8 and all(r['passed'] for r in value['cases'])
    for label in ['original-input', 'original-io']:
        value = read(B / label / 'raw.json'); assert value['source_query_count'] == 8 and value['source_query_requests'] == 0
    parent = read(D / 'S4_02_M06_K02_CREATOR_C06_J04_DISK_CONTRACT_2026_12_12.json'); assert [r['id'] for r in parent['cases']] == [f'L{i:02}' for i in range(1, 9)]
    previous = read(D / 'S4_02_M06_K02_CREATOR_C06_J04_LEGACY_RETRY_ACCEPTANCE_2026_12_12.json'); exact(previous['verification'])
    for label in ['build', 'canonical-build']:
        value = read(B / label / 'outcome.json'); assert value['exit_code'] == 0 and not value['timeout']; exact(value['stdout']); exact(value['stderr'])
    for value in read(B / 'canonical-summary.json').values():
        exact(value)
    validate_record(read(B / 'release-provenance.json'), source, R / 'bin/Cubatarium.exe')
    assert ref(B / 'tested-Cubatarium.exe')['sha256'] == ref(R / 'bin/Cubatarium.exe')['sha256']
    mutations = 0
    for needle in ['!input.initialized||!input.active||!input.InputColumnsUpper()', '!world.Persistence->IsTerrainReadAdmissionSourceBound(world,read)',
                   'Input.LegacyKnown&&ChunkFileIndex<ChunkFiles.size()&&ChunkFiles[ChunkFileIndex]==path', 'Input.SpatialPlan&&Input.SpatialRectangle.Contains(ground.x,ground.z)',
                   'ingress.Complete()&&ingress.owner==streamer&&ingress.manager==&world.BlockWorld.GetChunkManager()',
                   'Kind==WorldCoopKind::Save&&CurrentPhase==Phase::Init&&world.BlockWorld.GetChunkManager().GetUnresolvedTerrainColumnRead()']:
        try:
            source_checks(code.replace(needle, 'true', 1))
        except AssertionError:
            mutations += 1
        else:
            raise AssertionError(('reader accepted missing binding', needle))
    for index in range(6):
        changed = copy.deepcopy(raw); changed['cases'][index]['passed'] = False
        try:
            cases(changed)
        except AssertionError:
            mutations += 1
        else:
            raise AssertionError(('reader accepted failed group', index))
    ref(__file__); ref(R / 'src/Test/TerrainCreatorCooperativeDiskContextFixture.h')
    result = dict(status='PASS_C06_J04_ALL_EIGHT_COOPERATIVE_DISK_GATES', source_sha256=source['sha256'], references=list(refs.values()), actual_cases=raw['cases'],
                  original_cases=parent['cases'], production_delta=production_delta, original_production_projection_restored=True,
                  reader_mutations_rejected=mutations, borrowed_value_extents_bytes=168+256+120+24, compiler_stack_frame_or_peak_claimed=False,
                  new_fixed_fields=0, new_heap_TLS_owners=0, new_queues=0, new_quotas=0,
                  J04_cases_complete=8, J04_cases_total=8, J04_complete=True, C06_cases_complete=4, C06_cases_total=8, C06_complete=False,
                  context_phases_complete=5, context_phases_total=8, K02_complete=False, M06_complete=False, full_S0_S6_complete=False,
                  acceptance_requires_commit_and_postcommit_witness=True)
    (B / 'verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(result['status'], 'references', len(refs), 'reader controls', mutations)

if __name__ == '__main__':
    main()
