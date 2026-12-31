"""Actual generation/IO guard ceilings,source projection and Release evidence."""
import copy,hashlib,json,subprocess,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];D=R/'docs/streaming';B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-indexed-r1';REFS={}
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p.resolve()),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def process(v,limit=1200):
    assert v['exit_code']==0 and not v['timeout'] and 0<v['seconds']<=limit
    verify(v['stdout']);verify(v['stderr'])
def indexed(v):
    assert v['status']=='PASS_CURRENT_GENERATION_IO_CONTRIBUTIONS_TERRAIN_RELIGHT_AND_K02_JOIN_OPEN' and 'exception' not in v and not v['K02_complete'] and not v['M06_complete']
    assert [x['id'] for x in v['cases']]==['X01','X02'] and all(x['passed'] for x in v['cases'])
    a,b=[x['detail'] for x in v['cases']]
    assert [a[k] for k in ('default_state_capacity','active_request_capacity','configured_capacity','accepted_requests','queries','query_requests')]==[2048,1024,2,2,8,0]
    for k in ('third_refused','cap_decrease_preserved_work','missing_source_rejected','cancelled_guards'):assert a[k]
    assert [b[k] for k in ('read_plan_limit','save_batch_limit','save_marker_limit','coarse_columns_upper','idle_plans','active_plans','actual_guard_bit','queries','query_requests')]==[32,256,256,544,0,1,16,8,0]
    assert b['coarse_columns_upper']==sum(b[k] for k in ('read_plan_limit','save_batch_limit','save_marker_limit'))
    for k in ('old_source_rejected','strong_count_preserved','missing_source_rejected','overflow_rejected','actual_cancel_ack'):assert b[k]
def main():
    assert not (B/'verification.json').exists()
    summary=read(B/'summary.json');reg=linked(summary['registration']);linked(reg['contract']);verify(reg['driver']);verify(summary['executable']);current=source_snapshot(R);assert reg['source']==current
    process(read(B/'build/outcome.json'));rows={}
    for row in summary['rows']:
        out=linked(row['outcome']);process(out);assert out['command']==[summary['executable']['path'],row['route'],row['raw']['path']];rows[row['id']]=linked(row['raw'])
    assert set(rows)=={'indexed','original-retention'};indexed(rows['indexed'])
    v=rows['original-retention'];assert v['status']=='PASS_FOCUSED_M01_REQUIRES_AFFECTED_CONTROL_AND_COMMITTED_WITNESS' and 'exception' not in v
    assert v['boundary_checks']==[True,True,True] and [x['id'] for x in v['cases']]==['G'+str(i) for i in range(1,8)] and all(x['passed'] for x in v['cases'])
    guards={x['id']:x['detail'] for x in v['cases']};assert guards['G4']['real_requested_state'] and guards['G4']['real_cancel_and_retirement'] and guards['G6']['actual_cold_read_plan'] and guards['G6']['actual_cancel_ack']
    assert [guards['G7'][k] for k in ('record_sentinel_bytes','record_node_bytes','record_payload_bytes','new_per_record_fields')]==[304,304,240,0]
    prior=reg['prior_source'];delta={p for p in set(prior['files'])|set(current['files']) if prior['files'].get(p)!=current['files'].get(p)}
    generation='src/World/Chunks/ChunkLoadScheduler.h';io='src/World/Persistence/TerrainIoInstallSource.h';decl='src/Test/CooperativeTerrainLifecycleSourceFixture.h';cli='src/Test/WorldOwnedStorageTest.cpp';fixture='src/Test/ColumnIndexedCoarseBoundsFixture.h'
    assert delta=={generation,io,decl,cli,fixture}
    def old(p):
        blob=subprocess.check_output(['git','show',reg['head']+':'+p],cwd=R);versions=[v for v in (blob,blob.replace(b'\n',b'\r\n')) if hashlib.sha256(v).hexdigest()==prior['files'][p]];assert versions,p
        target=B/'prior-source'/p;target.parent.mkdir(parents=True,exist_ok=True)
        if target.exists():assert target.read_bytes()==versions[0]
        else:target.write_bytes(versions[0])
        ref(target);return blob.decode('utf-8').replace('\r\n','\n')
    gm='    // IsPending only accepts keys in States. This source is its configured\n    // producer ceiling,not the current state count or active-request cap.\n    std::optional<size_t> PendingColumnsUpper() const noexcept\n    {return CountsComplete()?std::optional<size_t>{state_capacity}:std::nullopt;}\n'
    text=(R/generation).read_text(encoding='utf-8');assert text.count(gm)==1 and text.replace(gm,'')==old(generation)
    im='  // The actual coarse retirement guard reads these three indexed owners.\n  // Other IO output/receipt contributions retain their separate N11 bounds.\n  std::optional<size_t> CoarseGuardColumnsUpper() const noexcept\n  {\n    if(!Complete())return std::nullopt;\n    if(!reads.io_enabled)return size_t{0};\n    if(saves.batch_limit>SIZE_MAX-reads.plan_limit)return std::nullopt;\n    const auto combined=reads.plan_limit+saves.batch_limit;\n    if(saves.marker_limit>SIZE_MAX-combined)return std::nullopt;\n    return combined+saves.marker_limit;\n  }\n'
    text=(R/io).read_text(encoding='utf-8');assert text.count(im)==1 and text.replace(im,'')==old(io)
    text=(R/decl).read_text(encoding='utf-8');assert text.replace('  static Json RunIndexedCoarseBounds(const std::filesystem::path &report);\n','')==old(decl)
    text=(R/cli).read_text(encoding='utf-8');begin=text.index('    if(argc==3&&std::string(argv[1])=="--column-indexed-coarse-bounds")\n');end=text.index('    if(argc==3&&std::string(argv[1])=="--column-interest-domain-bound")\n',begin)
    assert (text[:begin]+text[end:]).replace('#include "Test/ColumnIndexedCoarseBoundsFixture.h"\n','')==old(cli)
    for p in delta:ref(R/p)
    # Actual guard/index/admission wiring,not a diagnostic census ceiling.
    p='src/World/Chunks/ChunkLoadScheduler.cpp';text=(R/p).read_text(encoding='utf-8');ref(R/p)
    begin=text.index('bool UChunkLoadScheduler::IsPending(');end=text.index('ChunkLoadState UChunkLoadScheduler::GetState(',begin);body=text[begin:end]
    for token in ('States.find(coord)','it == States.end()','ChunkLoadState::Absent','ChunkLoadState::Committed'):assert token in body
    assert 'States.size() >= MetadataCapacity' in text and 'out.state_capacity=MetadataCapacity;' in text
    p='src/World/Persistence/WorldPersistence.cpp';text=(R/p).read_text(encoding='utf-8');ref(R/p)
    begin=text.index('bool UWorldPersistence::HasTerrainColumnIoOwner(');end=text.index('TerrainReadAdmissionSource UWorldPersistence::ReadTerrainReadAdmissionSource(',begin);body=text[begin:end]
    assert 'i<3' in body and 'QueryColumnMetadataOwnerCell(' in body and 'PendingAsyncColumnLoadSlices.size() + PendingAsyncColumnSaveSlices.size()' in body and 'ChunkStorage->PendingSaveColumns.size()' in body
    assert 'out.plan_limit=kMaxPendingTerrainColumnLoads;' in text and 'out.batch_limit=UAsyncChunkIO::kMaxOutstandingWrites;' in text and 'out.marker_limit=UAsyncChunkIO::kMaxOutstandingWrites;' in text
    for p in ('src/World/Streaming/WorldStreaming.cpp','src/World/Persistence/TerrainReadAdmissionSource.h','src/World/Persistence/TerrainSaveAdmissionSource.h'):
        ref(R/p);assert current['files'][p]==prior['files'][p]
    canonical=read(B/'canonical-summary.json');out=linked(canonical['outcome']);process(out,2400);assert out['command'][1:]==['-B','tools/release_build_with_provenance.py']
    validate_record(linked(canonical['provenance']),current,verify(canonical['executable']));validate_record(linked(canonical['provenance']),current,R/'bin/Cubatarium.exe')
    controls=[]
    for name in ('active-cap-confusion','lost-generation-work','passive-generation-allocation','wrong-IO-sum','IO-overflow-accepted','strong-owner-lost','missing-IO-source','lost-cancel-ack'):
        bad=copy.deepcopy(rows['indexed']);a,b=[x['detail'] for x in bad['cases']]
        if name=='active-cap-confusion':a['default_state_capacity']=1024
        elif name=='lost-generation-work':a['cap_decrease_preserved_work']=False
        elif name=='passive-generation-allocation':a['query_requests']=1
        elif name=='wrong-IO-sum':b['coarse_columns_upper']=543
        elif name=='IO-overflow-accepted':b['overflow_rejected']=False
        elif name=='strong-owner-lost':b['strong_count_preserved']=False
        elif name=='missing-IO-source':b['missing_source_rejected']=False
        else:b['actual_cancel_ack']=False
        try:indexed(bad)
        except AssertionError:controls.append(name)
        else:raise AssertionError('unrejected indexed source control '+name)
    assert source_snapshot(R)==current
    result=dict(status='PASS_M06_K02_GENERATION_IO_COMPONENTS_RELEASE_AND_SOURCE',source_sha256=current['sha256'],summary=ref(B/'summary.json'),reader=ref(__file__),contract=reg['contract'],generation_default_columns_upper=2048,IO_default_guard_columns_upper=544,actual_generation_admission_pressure_and_cancel=True,actual_IO_plan_guard_and_cancel=True,passive_queries_per_component=8,new_per_record_fields=0,new_fixed_owner_fields=0,original_M01_groups_pass=7,production_method_only_projection=True,negative_controls=controls,refs=list(REFS.values()),generation_component_complete=True,IO_component_complete=True,K02_complete=False,M06_complete=False,N14_complete=False,A05_complete=False,whole_N_qualified=False,full_S0_S6_complete=False,remaining_K02=['terrain predecessor/admitted ingress','async relight real protected column admission/conservation','complete five-source world/frame/context binding'])
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'],len(REFS),'references',len(controls),'reader controls')
if __name__=='__main__':main()
