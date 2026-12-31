"""Independent actual I03 synchronous IO context join, not whole C05."""
import hashlib,json,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c05-i03-r1';refs={}
def ref(p):
 p=Path(p);d=p.read_bytes();v=dict(path=str(p),bytes=len(d),sha256=hashlib.sha256(d).hexdigest());refs[str(p)]=v;return v
def checkrefs(v):
 if isinstance(v,dict):
  if {'path','bytes','sha256'}<=v.keys():assert ref(v['path'])==v,v['path']
  for x in v.values():checkrefs(x)
 elif isinstance(v,list):
  for x in v:checkrefs(x)
def read(p):
 ref(p);v=json.loads(Path(p).read_text(encoding='utf-8-sig'));checkrefs(v);return v
def checks(s):
 start=s.index('        const int loaded = [&]');end=s.index('        const int highest_disk_cy',start);body=s[start:end]
 for needle in ['world.Streaming.get()==this','ingress.Complete()','ingress.manager==&world.BlockWorld.GetChunkManager()','ingress.owner==Streamer.get()','persistence.ReadTerrainReadAdmissionSource(world)','persistence.IsTerrainReadAdmissionSourceBound(world,source)','coord.y==0&&settings.MinHeight<=settings.MaxHeight','FloorDiv(settings.MinHeight,CHUNK_SIZE)','FloorDiv(settings.MaxHeight,CHUNK_SIZE)','declared?TerrainCreationProducerKind::Io:TerrainCreationProducerKind::Unsupported','BeginTerrainProducerInput(']:assert needle in body,needle
 assert body.index('BeginTerrainProducerInput(')<body.index('return persistence.LoadTerrainColumn(')
 assert s.index('if (settings.AsyncChunkIo)',s.index('auto UWorldStreaming::MakeStoredInitStreamerCallbacks0'))<start

def main():
 assert not (B/'verification.json').exists();s=source_snapshot(R);assert read(B/'registration.json')['source']==s
 summary=read(B/'summary.json');read(B/'canonical-summary.json')
 for row in summary['rows']:
  outcome=read(row['outcome']['path']);raw=read(row['raw']['path']);assert outcome['exit_code']==0 and not outcome['timeout'] and raw['status'].startswith('PASS')
 raw=read(B/'sync/raw.json');assert raw['status']=='PASS_C05_I03_ACTUAL_SYNCHRONOUS_IO_CONTEXTS_ONLY' and [c['id'] for c in raw['cases']]==['S01','S02','S03','S04','S05','S06','S07','S08'] and all(c['passed'] for c in raw['cases']);c={v['id']:v['detail'] for v in raw['cases']}
 for k in ['S01','S02']:assert c[k]['actual_cell']==8 and c[k]['preallocation_witnesses']==1 and c[k]['passive_queries']==8 and c[k]['ordinary_query_allocations']==0
 for k in ['S03','S04']:assert c[k]['actual_AIR_preallocation_witness'] and c[k]['read_allocation_requests']==0 and c[k]['scope_retired']
 assert c['S03']['explicit_decoded'] and c['S03']['whole_column_loaded'] and not c['S04']['explicit_decoded'] and not c['S04']['whole_column_loaded']
 assert all(c['S05'].values()) and all(c['S06'].values()) and all(c['S07'].values())
 assert c['S08']['actual_file_miss'] and c['S08']['scope_value_bytes']==24 and c['S08']['ingress_source_value_bytes']==120 and c['S08']['read_source_value_bytes']>0
 layout=c['S08']['layout']['base'];assert (layout['state_bytes'],layout['source_bytes'],layout['manager_bytes'],layout['world_bytes'],layout['record_payload_bytes'])==(40,72,1056,19744,240)
 validate_record(read(B/'release-provenance.json'),s,R/'bin/Cubatarium.exe');assert ref(B/'tested-Cubatarium.exe')['sha256']==ref(R/'bin/Cubatarium.exe')['sha256']
 prior=read(B.parent/'n14-m06-k02-creator-c05-i02-prefix-fixed-r3/registration.json')['source']['files'];delta=sorted(k for k in set(prior)|set(s['files']) if prior.get(k)!=s['files'].get(k));assert delta==sorted(['src/Test/TerrainCreatorGenerationContextFixture.h','src/Test/TerrainCreatorIoContextFixture.h','src/Test/TerrainIoInstallSourceFixture.h','src/Test/WorldOwnedStorageTest.cpp','src/World/Streaming/WorldStreaming.cpp']),delta
 p=R/'src/World/Streaming/WorldStreaming.cpp';ref(p);current=p.read_text();checks(current);assert (B/'preimages/src/World/Streaming/WorldStreaming.cpp').read_bytes()==p.read_bytes()
 baseline=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c05-i03-registration-r1/src/World/Streaming/WorldStreaming.cpp';before=baseline.read_text();ref(baseline)
 start=current.index('        const int loaded = [&]');end=current.index('        const int highest_disk_cy',start);old_start=before.index('        const int loaded = persistence.LoadTerrainColumn(');old_end=before.index('        const int highest_disk_cy',old_start);assert current[:start]+before[old_start:old_end]+current[end:]==before
 changes=[('world.Streaming.get()==this','true'),('ingress.Complete()','true'),('ingress.manager==&world.BlockWorld.GetChunkManager()','true'),('ingress.owner==Streamer.get()','true'),('persistence.IsTerrainReadAdmissionSourceBound(world,source)','true'),('coord.y==0&&settings.MinHeight<=settings.MaxHeight','true'),('FloorDiv(settings.MinHeight,CHUNK_SIZE)','0'),('FloorDiv(settings.MaxHeight,CHUNK_SIZE)','0'),('declared?TerrainCreationProducerKind::Io:TerrainCreationProducerKind::Unsupported','TerrainCreationProducerKind::Io'),('BeginTerrainProducerInput(','MissingScope(')]
 for a,b in changes:
  assert a in current
  try:checks(current.replace(a,b,1))
  except (AssertionError,ValueError):pass
  else:raise AssertionError(('reader mutation escaped',a))
 ref(__file__);ref(R/'docs/streaming/S4_02_M06_K02_CREATOR_C05_I03_SYNC_CONTRACT_2026_12_12.json')
 result=dict(status='PASS_C05_I03_ACTUAL_SYNCHRONOUS_IO_CONTEXTS_ONLY',source_sha256=s['sha256'],references=list(refs.values()),compile_input_delta=delta,actual_cases=8,reader_mutations_rejected=10,borrowed_value_sizes={k:c['S08'][k] for k in ['read_source_value_bytes','ingress_source_value_bytes','scope_value_bytes']},C05_cases_complete=3,C05_cases_total=8,context_phases_complete=4,context_phases_total=8,C05_complete=False,K02_numeric_components_complete=4,K02_complete=False,M06_complete=False,full_S0_S6_complete=False)
 (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps({k:v for k,v in result.items() if k not in ['references','compile_input_delta']}))
if __name__=='__main__':main()
