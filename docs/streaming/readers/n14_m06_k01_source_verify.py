"""Finite actual M06 source/guard inventory only; no numeric qualification."""
import copy,hashlib,json,re,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];D=R/'docs/streaming';B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k01-source-r1';REFS={}
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p.resolve()),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def text(p):ref(R/p);return (R/p).read_text(encoding='utf-8')
def enum(p,name):
    value=text(p);m=re.search(r'enum class '+name+r'[^\{]*\{([^}]+)\}',value);assert m,name
    return [s.strip().split('=')[0].strip() for s in m[1].split(',') if s.strip() and s.strip() not in ('Count','Unknown')]
def check(groups):
    assert {k:len(v) for k,v in groups.items()}==dict(coarse=5,metadata=6,retry=6,birth_apis=11,semantic_producers=28,boundary=7)
    assert groups['coarse']==['Interest','Terrain','Generation','Relight','Io'] and groups['metadata']==['Read','SaveBatch','SaveVeto','Deferred','Fifo','Visible']
    assert groups['retry']==['ExplicitLifetime','EmptyInput','Coarse','Metadata','KnownAir','LightSample'] and groups['boundary']==['R%02d'%i for i in range(1,8)]
    assert len(set(groups['birth_apis']))==11 and len(set(groups['semantic_producers']))==28
def main():
    assert not B.exists(),'fresh K01 artifact directory'
    cp=D/'S4_02_N14_M06_FINITE_DOMAIN_CONTRACT_2026_12_12.json';contract=read(cp);assert [x['id'] for x in contract['cases']]==['K%02d'%i for i in range(1,9)]
    source=source_snapshot(R);m05=read(D/'S4_02_M05_COMMITTED_ACCEPTANCE_2026_12_12.json');assert m05['M05_complete'] and m05['source_sha256']==source['sha256']
    proof05=read(m05['verification']['path']);assert ref(m05['verification']['path'])==m05['verification'] and proof05['all_M05_gates_pass']
    witness=read(m05['required_committed_witness']);assert witness['M05_complete'] and witness['receipt']==ref(D/'S4_02_M05_COMMITTED_ACCEPTANCE_2026_12_12.json')
    certs=['S4_02_A05_N14_I_COARSE_GUARD_SOURCE_2026_12_04.json','S4_02_A05_N14_II_M02_METADATA_SOURCE_2026_12_04.json','S4_02_A05_N14_II_M03_RETRY_SAMPLE_SOURCE_2026_12_04.json','S4_02_M04_COMMITTED_ACCEPTANCE_2026_12_11.json','S4_02_A05_N09_RESIDENCY_SOURCE_2026_12_04.json','S4_02_A05_N10_GENERATION_SOURCE_2026_12_04.json','S4_02_A05_N11_IO_OWNERSHIP_SOURCE_2026_12_04.json']
    for name in certs:assert read(D/name)['status'].startswith('PASS')
    streaming=text('src/World/Streaming/WorldStreaming.cpp');persistence=text('src/World/Persistence/WorldPersistence.cpp')
    groups=dict(coarse=enum('src/World/Streaming/ColumnRetentionOwnerSource.h','ColumnRetentionOwnerCell'),metadata=enum('src/World/Persistence/ColumnMetadataOwnerSource.h','ColumnMetadataOwnerCell'),retry=enum('src/World/Streaming/ColumnRetrySampleSource.h','ColumnRetryOwnerCell'),birth_apis=enum('src/World/Streaming/ColumnRecordBirthSource.h','ColumnRecordBirthCell'),semantic_producers=enum('src/World/Streaming/ColumnRecordBirthSource.h','ColumnRecordProducerKind'),boundary=[x['id'] for x in proof05['source_families']]);check(groups)
    bodies={}
    for group,signature,end in [('coarse','std::optional<bool> UWorldStreaming::QueryColumnRetentionOwnerCell(', 'bool UWorldStreaming::HasColumnWorkRetentionOwner('),('retry','std::optional<bool> UWorldStreaming::QueryColumnRetryOwnerCell(', 'bool UWorldStreaming::CanRetireTerrainRetry(')]:
        bodies[group]=streaming[streaming.index(signature):streaming.index(end,streaming.index(signature))]
        for cell in groups[group]:assert 'case Column'+('Retention' if group=='coarse' else 'Retry')+'OwnerCell::'+cell+':' in bodies[group]
    begin=persistence.index('std::optional<bool> UWorldPersistence::QueryColumnMetadataOwnerCell(');end=persistence.index('bool UWorldPersistence::HasTerrainColumnIoOwner(',begin);bodies['metadata']=persistence[begin:end]
    for cell in groups['metadata']:assert 'case ColumnMetadataOwnerCell::'+cell+':' in bodies['metadata']
    for token in ('std::abs(int64_t(column.x)-focus.x)','std::max(0,radius)','HasResidentTerrainColumn(ground)','ChunkScheduler->IsPending(ground)','IsAsyncRelightColumnInFlight(column)','HasTerrainColumnIoOwner(ground)'):assert token in bodies['coarse']
    for token in ('!job.follows_terrain_column_lifetime','job.block_positions.empty()','HasColumnWorkRetentionOwner','HasTerrainColumnMetadataOwner','known_air_output_sections','light_sample_output_sections'):assert token in bodies['retry']
    begin=streaming.index('UWorldStreaming::RecordRetirementResult UWorldStreaming::RetireUnownedColumnRecords(');end=streaming.index('bool UWorldStreaming::TryRetireTerrainWorkForWorldReplace()',begin);sweep=streaming[begin:end]
    for token in ('std::min(budget, size_t{32})','result.deferred_limit = unlimited;','if (limit_history)','side * side','GetResidentTerrainColumnCount()','ChunkScheduler->States.size()','world.AsyncRelightColumnsInFlight.size()','GetTerrainColumnIoOwnerCountUpperBound()','queues.fifo_keys, queues.visible_reservations','result.deferred_limit = add_bounded(owners, visit_budget);','result.related_limit = add_bounded(result.deferred_limit, deferred_count());','DeferredRelightRetries.RetireTerrainColumns','while (remaining != 0 && count() > limit)','if (keys.empty())'):assert token in sweep
    assert sweep.index('result.deferred_visited')<sweep.index('result.retry_visited')<sweep.index('result.marker_visited')<sweep.index('result.visited = sweep')
    assert 'constexpr int kTerrainRelightFifoCapacity = 96;' in persistence and 'constexpr int kVisibleDrawGateRelightTargetLimit = 8;' in persistence
    scheduler=text('src/World/Chunks/ChunkLoadScheduler.h');assert 'kMaxActiveGenerationRequests = 1024' in scheduler and 'MetadataCapacity{2*kMaxActiveGenerationRequests}' in scheduler
    for p in ['src/World/Chunks/TerrainCreationSource.h','src/World/Chunks/TerrainIngressSource.h','src/World/Chunks/TerrainResidencySource.h','src/World/Streaming/DirectTerrainWorldSource.h','src/World/Streaming/CooperativeTerrainHandoffSource.h','src/World/Persistence/TerrainIoInstallSource.h','src/World/Persistence/TerrainReadAdmissionSource.h','src/World/Persistence/TerrainSaveAdmissionSource.h','src/World/Streaming/ColumnRecord.h']:
        text(p)
    birth=text('src/World/Streaming/ColumnRecordBirthSource.h');assert 'not a future admission' in birth and 'a configured future admission ceiling or global N' in birth
    guard_rows=[]
    later=dict(coarse='K02',metadata='K03',retry='K04',birth_apis='K05',semantic_producers='K05',boundary='K06')
    for group,items in groups.items():
        for item in items:guard_rows.append(dict(group=group,id=item,next_case=later[group],verdict='MAPPED_NOT_NUMERICALLY_QUALIFIED'))
    facts=[dict(id='L01',fact='Current coarse5/metadata6/retry6 source values classify real owners;they do not expose future numeric producer caps.'),dict(id='L02',fact='Actual bounded-history sweep uses interest square plus current terrain/generation/relight/IO/FIFO/visible owner counts,32 initial visits and remaining deferred overlap. These runtime counts require real producer ceilings at K02-K07.'),dict(id='L03',fact='FIFO96 and visible8 are real declared limits,not yet a complete all-producer M06 bound;generation1024 is an active request cap,metadata2048 is a distinct source.'),dict(id='L04',fact='Zero budget exits on empty collected keys;limit_history=false leaves SIZE_MAX limits;allocation exceptions can interrupt sweeps. No universal post-sweep bound is proved by the limit variable.'),dict(id='L05',fact='M04 declarations-so-far and M05 exact signed XYZ/lifecycle do not establish future birth/cardinality. Flow/boundary accepted obligations must be associated with actual guards before limit claims.'),dict(id='L06',fact='N15/N16/P3/P4 still own full default/global union/admission/transient/retirement acceptance;M06 must supply complete finite components,not current peaks.')]
    controls=[]
    for group in groups:
        bad=copy.deepcopy(groups);bad[group].pop()
        try:check(bad)
        except AssertionError:controls.append('missing-'+group)
        else:raise AssertionError('unrejected omitted source class')
    assert source_snapshot(R)==source
    result=dict(status='PASS_M06_K01_CURRENT_SOURCE_GUARD_INVENTORY_ONLY',contract=ref(cp),reader=ref(__file__),source_sha256=source['sha256'],groups=groups,rows=guard_rows,facts=facts,negative_controls=controls,refs=list(REFS.values()),K01_complete=True,M06_cases_complete=1,M06_cases_total=8,M06_complete=False,N14_complete=False,A05_complete=False,whole_N_qualified=False,full_S0_S6_complete=False,next_case='K02 coarse producer cardinality source')
    B.mkdir();(B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'],len(guard_rows),'mapped rows',len(controls),'reader controls')
if __name__=='__main__':main()
