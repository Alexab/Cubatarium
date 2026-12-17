"""C07 loaded-only/vertical closure, real coordinate boundary and omission controls."""
import copy
import hashlib
import json
import sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];D=R/'docs/streaming'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
BASE=R/'build/desktop-msvc/s4-blockmerge-source';B=BASE/'n14-m06-k02-creator-c07-closure-r2';O=BASE/'n14-m06-k02-creator-c07-minimum-baseline-r1';refs={}

def ref(path):
    path=Path(path);data=path.read_bytes();value=dict(path=str(path),bytes=len(data),sha256=hashlib.sha256(data).hexdigest());refs[str(path)]=value;return value
def exact(value):assert ref(value['path'])==value,value['path']
def read(path):ref(path);return json.loads(Path(path).read_text(encoding='utf-8-sig'))

def cases(raw):
    assert raw['status']=='PASS_PHYSICS_CREATOR_HORIZONTAL_CLOSURE_REQUIRES_JOIN'
    assert [r['id'] for r in raw['cases']]==['P02','P03','P04','P05','P06','P07'] and all(r['passed'] for r in raw['cases'])
    c={r['id']:r['detail'] for r in raw['cases']}
    assert c['P02']==dict(missing_horizontal_and_vertical_rejected=True,loaded_fluid_data=9,known_AIR_not_materialized=True,no_new_horizontal_owner=True)
    minimum=c['P03']['minimum'];assert minimum['status']=='PASS_MINIMUM_FALLING_COORDINATE_GUARD' and not minimum['definition_can_fall'] and not minimum['registry_can_fall']
    assert minimum['minimum_source_retained'] and minimum['source_unchanged'] and minimum['opposite_loaded_AIR']
    rows=c['P03']['ordinary_signed_cases'];assert [(r['registry_api'],r['source_y']) for r in rows]==[(False,-16),(False,0),(False,16),(True,-16),(True,0),(True,16)]
    for row in rows:
        assert row['preallocation_witnesses']==1 and row['passive_queries']==8 and row['ordinary_query_allocations']==0
        assert row['horizontal_columns']==1 and row['destination_data']==8
    assert [r['registry_api'] for r in c['P04']]==[False,True]
    for row in c['P04']:
        assert row['actual_refusal'] and row['source_preserved'] and row['same_source_retry']
        assert row['ordinary_recovery_allocations']==0 and row['horizontal_columns']==1
    assert c['P05']==dict(unknown_target_not_created=True,known_AIR_same_owner_materialized=True,direct_contact_loaded_only=True,fire_spread_loaded_only=True,passive_queries=8)
    assert c['P06']==dict(raw_unknown_data_retained=True,unknown_history_preserved=True,passive_queries=8,ordinary_query_allocations=0)
    for key,value in dict(state_bytes=40,source_bytes=72,manager_bytes=1056,world_bytes=19744,record_payload_bytes=240,streamer_bytes=1632).items():assert c['P07'][key]==value

def main():
    assert not (B/'verification.json').exists();source=source_snapshot(R);assert read(B/'registration.json')['source']==source
    contract=read(D/'S4_02_M06_K02_CREATOR_C07_EXECUTION_CONTRACT_2026_12_12.json');assert [r['id'] for r in contract['cases']]==[f'P{i:02}' for i in range(1,9)]
    original={}
    for value in contract['preimages']:
        exact(value);p=Path(value['path']);relative=p.relative_to(BASE/'n14-m06-k02-creator-c07-registration-r1/preimages').as_posix();original[relative]=p.read_text()
    guard='  if (blockPos.y <= min_world_y)\n  {\n    return false;\n  }\n'
    for name in ['FallingBlockRules.cpp','FallingBlockRulesRegistry.cpp']:
        key='src/World/Physics/'+name;file=R/key;ref(file);code=file.read_text();assert code.count(guard)==1
        assert code.index(guard)<code.index('  const glm::ivec3 below(')
        assert code.replace(guard,'',1)==original[key]
    for key in original:
        if not key.endswith(('FallingBlockRules.cpp','FallingBlockRulesRegistry.cpp')):
            ref(R/key);assert (R/key).read_text()==original[key]
    fill=(R/'src/World/Physics/FluidFillPolicy.cpp').read_text();assert fill.count('if (!blockWorld.GetChunkManager().HasChunk(')==2
    apply=fill[fill.index('void UFluidFillPolicy::ApplyFluidFill'):];assert apply.index('HasChunk(')<apply.index('blockWorld.SetBlock(')
    material=(R/'src/World/Physics/MaterialReactionRules.cpp').read_text();assert 'if (!block_world.QueryBlock(contact_pos).IsAir())' in material
    assert 'target_id == BLOCK_AIR || !registry.IsFlammable(target_id)' in material
    query=(R/'src/World/Chunks/ChunkManager.cpp').read_text();assert 'return HasLoadedAirSlice(chunkCoord) ? MakeAirQuery() : MakeUnloadedQuery();' in query
    assert 'TerrainCreation.Declare(TerrainCreationCell::Geometry,!HasResidentTerrainColumn({chunkCoord.x,0,chunkCoord.z}));' in query
    block_query=(R/'src/World/Chunks/BlockQuery.h').read_text();assert 'bool IsAir() const { return kind == BlockQueryKind::Air; }' in block_query
    prior=read(O/'registration.json')['source'];delta=sorted(k for k in set(source['files'])|set(prior['files']) if not k.startswith('src/Test/') and source['files'].get(k)!=prior['files'].get(k))
    assert delta==['src/World/Physics/FallingBlockRules.cpp','src/World/Physics/FallingBlockRulesRegistry.cpp']
    before=read(O/'baseline/raw.json');assert before['definition_can_fall'] and before['registry_can_fall'] and before['minimum_source_retained'] and before['source_unchanged']
    guard_contract=read(D/'S4_02_M06_K02_CREATOR_C07_MINIMUM_GUARD_CONTRACT_2026_12_12.json');exact(guard_contract['baseline'])
    raw=read(B/'closure/raw.json');cases(raw)
    summary=read(B/'summary.json');exact(summary['executable']);exact(summary['registration'])
    for row in summary['rows']:
        exact(row['raw']);exact(row['outcome']);out=read(Path(row['outcome']['path']))
        assert out['exit_code']==0 and not out['timeout'];exact(out['stdout']);exact(out['stderr']);assert read(Path(row['raw']['path']))['status'].startswith('PASS')
    for label in ['build','canonical-build','falling_blocks_stability_test','fluid_fill_policy_test','material_reaction_rules_test']:
        out=read(B/label/'outcome.json');assert out['exit_code']==0 and not out['timeout'];exact(out['stdout']);exact(out['stderr'])
        if label.endswith('_test'):
            exe=B/('tested-'+label+'.exe');ref(exe);assert out['command']==[str(exe)]
    core=read(B/'core-context/raw.json');assert all(r['passed'] for r in core['cases'])
    common=read(B/'common-source/raw.json');assert all(r['passed'] for r in common['cases'])
    # C06 implementation and all installed/source data types are unchanged;
    # only the registered two lower-coordinate predicate guards changed.
    c06=read(D/'S4_02_M06_K02_CREATOR_C06_ACCEPTANCE_2026_12_12.json');exact(c06['verification'])
    c06_source=read(BASE/'n14-m06-k02-creator-c06-j04-context-r1/registration.json')['source']
    for key in ['src/World/Core/WorldCooperativeOps.cpp','src/World/Core/WorldCooperativeOps.h','src/World/Chunks/TerrainCreationSource.h','src/World/Chunks/ChunkManager.cpp','src/World/Chunks/ChunkBuffer.cpp','src/World/Chunks/ChunkBuffer.h']:
        assert c06_source['files'][key]==source['files'][key],key;ref(R/key)
    addendum=read(D/'S4_02_M06_K02_CREATOR_C07_FIRE_EVENT_FIXTURE_ADDENDUM_2026_12_12.json');exact(addendum['failed_raw']);failed=read(Path(addendum['failed_raw']['path']));assert failed['status']=='FAIL' and failed['exception']=='actual fire spread writes only existing loaded flammable target'
    for value in read(B/'canonical-summary.json').values():exact(value)
    validate_record(read(B/'release-provenance.json'),source,R/'bin/Cubatarium.exe');assert ref(B/'tested-Cubatarium.exe')['sha256']==ref(R/'bin/Cubatarium.exe')['sha256']
    mutations=0
    for i in range(6):
        changed=copy.deepcopy(raw);changed['cases'][i]['passed']=False
        try:cases(changed)
        except AssertionError:mutations+=1
        else:raise AssertionError(('reader accepted failed group',i))
    for key in ['definition_can_fall','registry_can_fall']:
        changed=copy.deepcopy(raw);changed['cases'][1]['detail']['minimum'][key]=True
        try:cases(changed)
        except AssertionError:mutations+=1
        else:raise AssertionError(('reader accepted coordinate wrap',key))
    for name in ['TerrainCreatorPhysicsMinimumFixture.h','TerrainCreatorPhysicsClosureFixture.h']:ref(R/'src/Test'/name)
    ref(__file__)
    result=dict(status='PASS_C07_ALL_EIGHT_LOADED_ONLY_VERTICAL_CLOSURE_GATES',source_sha256=source['sha256'],references=list(refs.values()),original_cases=contract['cases'],actual_cases=raw['cases'],baseline=before,
                production_delta=delta,original_production_projection_restored=True,reader_mutations_rejected=mutations,new_fixed_fields=0,new_heap_TLS_owners=0,new_queues=0,new_quotas=0,
                new_production_source_scope_values=0,compiler_stack_frame_or_process_bound_claimed=False,C07_cases_complete=8,C07_cases_total=8,C07_complete=True,
                context_phases_complete=7,context_phases_total=8,K02_numeric_components_complete=4,K02_numeric_components_total=5,K02_complete=False,M06_complete=False,full_S0_S6_complete=False,
                acceptance_requires_commit_and_postcommit_witness=True)
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n');print(result['status'],'references',len(refs),'reader controls',mutations)

if __name__=='__main__':main()
