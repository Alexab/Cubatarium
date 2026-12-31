"""Independent I04 async delivery binding evidence, preserving all parent scope."""
import hashlib,json,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c05-i04-r3';L=B.parent/'n14-m06-k02-creator-c05-i04-layout-r1';refs={}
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
def checks(c):
 h=c['header'];s=c['io'];b=c['buffer'];p=c['persistence']
 assert 'private:\n  friend class UAsyncChunkIO;\n  struct DeliveryBinding' in h
 assert 'const uint64_t identity{NewRootStorageEpoch()};' in s
 assert 's.credit_identity!=r.readCredit->identity' in s and '!s.credit_identity' in s
 assert 's.producer!=&producer' in s and 's.registry!=&registry' in s
 assert 's.storage_identity!=storage.GetKnownAirEvidenceIdentity()' in s
 assert 'r.readCredit->outstanding.get()!=OutstandingLoads.get()' in s
 assert 'r.coord!=s.coord||r.demandId!=s.demand||r.token.coord!=s.token.coord||r.token.sequence!=s.token.sequence' in s
 assert 's.cancellation.owner_before(r.cancellation)' in s and 's.cancellation.lock().get()!=r.cancellation.get()' in s
 assert 'r.decodedBuffer->IsIoReadIdentity(s.credit_identity)' in s
 assert 'if(r.decodedBuffer)r.decodedBuffer->BindIoReadIdentity(s.credit_identity);' in s
 assert 'return RequestLoadImpl(nullptr,coord' in s
 assert 'producer.GetWorldFolderPath()==folder?&producer:nullptr' in s
 assert 'PrepareLoadPublication(result);' in h
 assert 'uint64_t IoReadIdentity{};' in b and 'Payload->IoReadIdentity==identity' in b
 assert 'AsyncChunkIo->RequestTerrainLoad(*this,coord' in p
 assert 'world.Persistence.get()!=this' in p and 'ingress.manager==&world.BlockWorld.GetChunkManager()' in p
 assert 'IsTerrainReadAdmissionSourceBound(world,source)&&load.token.IsValidFor(ground,state.token.sequence)' in p
 assert 'AsyncChunkIo->IsTerrainLoadResultBound(load,*this,*ChunkStorage,*world.BlockRegistry)' in p
 assert 'known_io_context(load.decodedBuffer->IsDecodedTerrainWriteSourceCurrent(frame))?' in p
 assert 'known_io_context(bool(air))?TerrainCreationProducerKind::Io:TerrainCreationProducerKind::Unsupported' in p

def main():
 assert not (B/'verification.json').exists();s=source_snapshot(R);assert read(B/'registration.json')['source']==s
 summary=read(B/'summary.json');read(B/'canonical-summary.json')
 for row in summary['rows']:
  outcome=read(row['outcome']['path']);raw=read(row['raw']['path']);assert outcome['exit_code']==0 and not outcome['timeout'] and raw['status'].startswith('PASS')
 raw=read(B/'async/raw.json');assert [v['id'] for v in raw['cases']]==['A01','A02','A03','A04','A05','A06','A07','A08'] and all(v['passed'] for v in raw['cases']);c={v['id']:v['detail'] for v in raw['cases']}
 assert len(c['A01'])==2 and all(v['delivery_queries']==8 and v['preallocation_queries']==8 and v['ordinary_query_allocations']==0 and v['actual_cell']==8 for v in c['A01'])
 assert c['A02']['explicit_decoded'] and not c['A03']['explicit_decoded'] and all(c[k]['AIR_preallocation_witness'] for k in ['A02','A03'])
 assert len(c['A04'])==2 and all(v['actual_data_retained'] and v['context_rejected'] for v in c['A04'])
 assert all(c['A05'].values()) and len(c['A06'])==4 and all(v['original_work_preserved'] for v in c['A06'])
 assert all(c['A07'].values())
 read(L/'registration.json');read(L/'summary.json');old=read(L/'layout/raw.json');now=c['A08'];assert (old['credit_bytes'],old['load_job_bytes'],old['load_result_bytes'],old['buffer_storage_bytes'])==(24,232,192,4672)
 assert now['io_object_bytes']==old['io_object_bytes']==2248 and now['read_slot_cap']==256
 delta={k:now[k]-old[k] for k in ['credit_bytes','load_job_bytes','load_result_bytes','buffer_storage_bytes']};assert all(v>=0 for v in delta.values()) and delta['credit_bytes']==8 and delta['load_job_bytes']==16 and delta['buffer_storage_bytes']==8
 base=now['base'];assert (base['state_bytes'],base['source_bytes'],base['manager_bytes'],base['world_bytes'],base['record_payload_bytes'])==(40,72,1056,19744,240)
 validate_record(read(B/'release-provenance.json'),s,R/'bin/Cubatarium.exe');assert ref(B/'tested-Cubatarium.exe')['sha256']==ref(R/'bin/Cubatarium.exe')['sha256']
 paths={'header':'src/World/IO/AsyncChunkIO.h','io':'src/World/IO/AsyncChunkIO.cpp','buffer':'src/World/Chunks/ChunkBuffer.h','persistence':'src/World/Persistence/WorldPersistence.cpp'};code={k:(R/p).read_text() for k,p in paths.items()}
 for k,p in paths.items():ref(R/p);assert (B/'preimages'/p).read_bytes()==(R/p).read_bytes()
 checks(code)
 copy=(R/'src/World/Chunks/ChunkBuffer.cpp').read_text();part=copy[copy.index('UChunkBuffer::StoragePtr UChunkBuffer::CreateStorage'):copy.index('void UChunkBuffer::StorageDelete')];assert 'IoReadIdentity' not in part
 prior=read(B.parent/'n14-m06-k02-creator-c05-i03-r1/registration.json')['source']['files'];changes=sorted(k for k in set(prior)|set(s['files']) if prior.get(k)!=s['files'].get(k));expected=['src/World/IO/AsyncChunkIO.h','src/World/IO/AsyncChunkIO.cpp','src/World/Chunks/ChunkBuffer.h','src/World/Persistence/WorldPersistence.cpp','src/Test/TerrainCreatorIoAsyncFixture.h','src/Test/TerrainIoInstallSourceFixture.h','src/Test/WorldOwnedStorageTest.cpp'];assert changes==sorted(expected),changes
 mutations=[('io','s.producer!=&producer','false'),('io','s.credit_identity!=r.readCredit->identity','false'),('io','!s.credit_identity','false'),('io','s.storage_identity!=storage.GetKnownAirEvidenceIdentity()','false'),('io','s.cancellation.owner_before(r.cancellation)','false'),('io','r.decodedBuffer->IsIoReadIdentity(s.credit_identity)','true'),('io','return RequestLoadImpl(nullptr,coord','return RequestLoadImpl(this,coord'),('header','PrepareLoadPublication(result);',';'),('persistence','AsyncChunkIo->IsTerrainLoadResultBound(load,*this,*ChunkStorage,*world.BlockRegistry)','true'),('persistence','world.Persistence.get()!=this','false')]
 for k,a,b in mutations:
  v=dict(code);assert a in v[k];v[k]=v[k].replace(a,b,1)
  try:checks(v)
  except AssertionError:pass
  else:raise AssertionError(('reader mutation escaped',k,a))
 pilot=B.parent/'n14-m06-k02-creator-c05-i04-r1';pr=read(pilot/'registration.json');read(pilot/'summary.json');read(pilot/'canonical-summary.json');validate_record(read(pilot/'release-provenance.json'),pr['source'],pilot/'tested-Cubatarium.exe')
 failed=B.parent/'n14-m06-k02-creator-c05-i04-r2';read(failed/'registration.json');bad=read(failed/'async/raw.json');assert bad['status']=='FAIL' and bad['exception']=='actual token numbers aligned without fabricating a token'
 for f in ['S4_02_M06_K02_CREATOR_C05_I04_FOREIGN_INGRESS_CONTROL_2026_12_12.json','S4_02_M06_K02_CREATOR_C05_I04_TOKEN_FIXTURE_ADDENDUM_2026_12_12.json']:ref(R/'docs/streaming'/f)
 ref(__file__);ref(R/'docs/streaming/S4_02_M06_K02_CREATOR_C05_I04_ASYNC_CONTRACT_2026_12_12.json')
 result=dict(status='PASS_C05_I04_ACTUAL_ASYNC_IO_CONTEXTS_ONLY',source_sha256=s['sha256'],references=list(refs.values()),compile_input_delta=changes,actual_cases=8,reader_mutations_rejected=10,layout_before=old,layout_after=now,layout_delta=delta,read_ring_capacity_extra_bytes=delta['load_result_bytes']*256,maximum_common_credit_extra_bytes=delta['credit_bytes']*(256+256+1+1),maximum_queued_read_capture_extra_bytes=delta['load_job_bytes']*256,per_buffer_storage_extra_bytes=delta['buffer_storage_bytes'],C05_cases_complete=4,C05_cases_total=8,context_phases_complete=4,context_phases_total=8,C05_complete=False,K02_numeric_components_complete=4,K02_complete=False,M06_complete=False,full_S0_S6_complete=False)
 (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps({k:v for k,v in result.items() if k not in ['references','compile_input_delta','layout_before','layout_after']}))
if __name__=='__main__':main()
