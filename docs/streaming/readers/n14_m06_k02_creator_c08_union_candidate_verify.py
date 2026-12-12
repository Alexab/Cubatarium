"""Actual six-term candidate evaluation,explicitly before production binding."""
import hashlib
import json
from pathlib import Path
import sys

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
from engine_build_provenance import source_snapshot,validate_record
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def function(text,signature):
    start=text.index(signature);opening=text.index('{',start);depth=1;end=opening+1
    while depth:
        if text[end]=='{':depth+=1
        elif text[end]=='}':depth-=1
        end+=1
    return text[start:end]

def main():
    base=Path(sys.argv[1]).resolve();refs=[]
    def reference(p):
        data=p.read_bytes();refs.append({'path':str(p.resolve()),'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()})
    source=source_snapshot(ROOT);assert read(base/'registration.json')['source']==source
    execution=read(base/'execution.json');assert execution['source_frozen'] and execution['source_sha256']==source['sha256']
    contract_path=ROOT/'docs/streaming/S4_02_M06_K02_CREATOR_C08_TERRAIN_UNION_CONTRACT_2026_12_12.json';contract=read(contract_path)
    for r in contract['preimages']:
        p=Path(r['path']);data=p.read_bytes();assert len(data)==r['bytes'] and hashlib.sha256(data).hexdigest()==r['sha256']
        name=p.as_posix().split('/preimages/',1)[1]
        if not name.startswith('src/Test/'):assert (ROOT/name).read_bytes()==data,'candidate must not change production: '+name
        reference(p);reference(ROOT/name)
    fixture=ROOT/'src/Test/TerrainUnionFixture.h';text=fixture.read_text(encoding='utf-8-sig')
    collector=function(text,'inline std::optional<std::array<uint64_t,6>> CooperativeTerrainInputSourceProbe::ReadTerrainUnionCandidate(')
    for token in ['ReadTerrainAdmittedColumnSource','ReadCooperativeTerrainHandoffSource','entry_reserve?h.admission.required_columns','ReadTerrainGenerationPlanSource','GetAdmittedGenerationOutputSourceSnapshot','bank.ReadAdmitted','IsTerrainGenerationPlanSourceCurrent','IsTerrainAdmittedColumnSourceCurrent','IsCooperativeTerrainHandoffSourceCurrent']:
        assert token in collector,token
    for forbidden in ['GetResidentTerrainColumnCount','GetTerrainResidencySourceSnapshot','declarations[','GetGenerationColumnWriteSource','GetWorldGenWriteExtents']:
        assert forbidden not in collector,forbidden
    air=function(text,'  static void Observe(size_t) noexcept')
    assert 'observation::Scope' not in air and 'observation::Snapshot' not in air
    assert 'if(Reading){++NestedRequests;return;}' in air and 'creation.declarations[1]&&!m.HasLoadedAirSlice(Coord)' in air
    assert 'n>=UINT64_MAX-sum' in function(text,'inline std::optional<uint64_t> CheckedTerrainUnionTerms(')
    result=read(base/'candidate.json');assert result['status']=='PASS_ACTUAL_TERRAIN_UNION_CANDIDATE_PRODUCTION_BINDING_OPEN'
    cases={c['id']:c for c in result['cases']};assert set(cases)=={'CANDIDATE_PUBLIC','CANDIDATE_DIRECT','CANDIDATE_WORKER','CANDIDATE_SCHEDULER','CANDIDATE_IO','CANDIDATE_DISK'} and all(c['passed'] for c in cases.values())
    snapshots=[]
    def inspect(value):
        if isinstance(value,dict):
            if 'parts_R_H_E_G_Qs_Qc' in value:
                terms=value['parts_R_H_E_G_Qs_Qc'];assert len(terms)==6 and all(0<=n<2**64-1 for n in terms) and sum(terms)==value['upper']<2**64-1;snapshots.append(terms)
            for v in value.values():inspect(v)
        elif isinstance(value,list):
            for v in value:inspect(v)
    inspect(result)
    assert all(any(row[i]>0 for row in snapshots) for i in range(6)),'each real operand needs a nonzero case'
    public=cases['CANDIDATE_PUBLIC']['detail'];assert public['cold_witnesses']==2 and public['passive_queries']==16 and public['query_allocations']==0
    assert public['refused']['upper']==public['after_retry']['upper'] and public['refused']['parts_R_H_E_G_Qs_Qc'][0]==1
    direct=cases['CANDIDATE_DIRECT']['detail'];assert direct['before']['parts_R_H_E_G_Qs_Qc'][3]==49 and direct['after']['parts_R_H_E_G_Qs_Qc'][3]==0 and direct['cold_witnesses']>0 and direct['passive_queries']==8*direct['cold_witnesses'] and direct['query_allocations']==0
    worker=cases['CANDIDATE_WORKER']['detail'];assert worker['prepared']['parts_R_H_E_G_Qs_Qc'][2]==25 and worker['active']['parts_R_H_E_G_Qs_Qc'][5]>=8 and worker['retarget']['parts_R_H_E_G_Qs_Qc'][5]==8 and worker['passive_queries']==8 and worker['query_allocations']==0
    scheduled=cases['CANDIDATE_SCHEDULER']['detail'];assert scheduled['ready']['parts_R_H_E_G_Qs_Qc'][4]>0 and scheduled['cold_witnesses']>0 and scheduled['passive_queries']==8*scheduled['cold_witnesses'] and scheduled['query_allocations']==0
    io=cases['CANDIDATE_IO']['detail'];assert io['geometry_queries']>0 and io['air_queries']==8 and io['air_nested_requests']==0
    disks=cases['CANDIDATE_DISK']['detail'];assert len(disks)==4 and {(v['spatial'],v['air']) for v in disks}=={(s,a) for s in [False,True] for a in [False,True]}
    assert all(v['air_queries']==8 if v['air'] else v['geometry_queries']==8 for v in disks)
    routes=execution['unit_routes'];assert len(routes)==17
    for name in routes:
        assert read(base/(name+'.json'))['status']!='FAIL';reference(base/(name+'.json'))
    for name in routes+['desktop']:
        assert read(base/(name+'.outcome.json'))['exit_code']==0
        for suffix in ['.outcome.json','.stdout','.stderr']:reference(base/(name+suffix))
    assert read(base/'unit-build.outcome.json')['exit_code']==0
    validate_record(read(base/'release-provenance.json'),source,base/'tested-Cubatarium.exe')
    assert hashlib.sha256((base/'tested-world_owned_storage_test.exe').read_bytes()).hexdigest()==execution['unit_exe_sha256']
    prior=base.with_name('n14-m06-k02-creator-c08-union-candidate-r3');assert read(prior/'candidate.outcome.json')['exit_code']==3221225725
    for name in ['registration.json','candidate.outcome.json','candidate.stdout','candidate.stderr']:reference(prior/name)
    for p in [contract_path,fixture,base/'registration.json',base/'execution.json',base/'execute.py',base/'unit-build.log',base/'unit-build.outcome.json',base/'release-provenance.json',base/'tested-world_owned_storage_test.exe',base/'tested-Cubatarium.exe',Path(__file__)]:reference(p)
    report={'status':'PASS_ACTUAL_TERRAIN_UNION_CANDIDATE_ONLY','source_sha256':source['sha256'],'refs':refs,'candidate_terms':6,'nonzero_actual_operands_proved':6,'cases':list(cases),'snapshot_sums_checked':len(snapshots),'production_unchanged':True,'air_witness':'Read-only BeforeAttempt callback under allocator lock;no nested Scope/Snapshot/counter sampling. Successful geometry/public/direct/worker scopes separately measure ordinary allocations.','production_union_complete':False,'T02_complete':False,'C08_complete':False,'K02_complete':False,'full_S0_S6_complete':False}
    with (base/'verification.json').open('x',encoding='utf-8') as out:json.dump(report,out,indent=2);out.write('\n')
    print(json.dumps({'status':report['status'],'refs':len(refs),'snapshot_sums_checked':len(snapshots)}))

if __name__=='__main__':main()
