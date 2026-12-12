"""Independent C04 evidence join. Reader mutations do not execute engine code."""
import hashlib,json,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c04-r3'
O=B.parent/'n14-m06-k02-creator-c04-baseline-r1'
refs={}
def ref(p):
 p=Path(p);d=p.read_bytes();v=dict(path=str(p),bytes=len(d),sha256=hashlib.sha256(d).hexdigest());refs[str(p)]=v;return v
def checkrefs(v):
 if isinstance(v,dict):
  if {'path','bytes','sha256'}<=v.keys():
   actual=ref(v['path']);assert actual==v,v['path']
  for x in v.values():checkrefs(x)
 elif isinstance(v,list):
  for x in v:checkrefs(x)
def read(p):
 ref(p);v=json.loads(Path(p).read_text(encoding='utf-8-sig'));checkrefs(v);return v
def codechecks(v):
 s=v['scheduler'];w=v['streaming'];b=v['buffer'];k=v['bank']
 assert 'declared?TerrainCreationProducerKind::Scheduler:TerrainCreationProducerKind::Unsupported' in s
 assert 'declared&&Streamer&&ingress.Complete()&&ingress.manager==&chunks&&ingress.owner==Streamer.get()?' in w
 assert 'const auto producer=world.BlockWorld.GetChunkManager().BeginTerrainProducerInput(' in w
 assert 'const auto producer=world.GetChunkManager().BeginTerrainProducerInput(' in s
 assert 'pending.resultSlot->source==GenerationSources&&pending.result.buffer.IsGenerationColumnSourceBoundTo(' in s
 assert 'terrainIngress&&terrainIngress->Read(chunks).Complete()&&pending.resultSlot&&' in s
 assert 'if(held_result)Completed.Push(std::move(*held_result));' in s
 assert 'for(auto *retry=&pending;retry!=ready.data()+ready.size();++retry)' in s
 assert 'if(retry->resultSlot)Completed.Push(std::move(*retry));' in s
 assert '!observer.owner.owner_before(owner)&&!owner.owner_before(observer.owner)' in b
 assert 'observer.serial==ticket.serial&&observer.index==ticket.index&&' in b
 assert 'Payload->State.WorldGenOwnerChunk!=coord' in b
 assert 'owner->bank.IsPublished(ticket,Payload->State.GenerationSource)' in b
 assert 'slot.live&&slot.serial==ticket.serial&&slot.state==State::Known&&slot.columns==source.columns_upper' in k
 assert 'Overflow||!source.Supported()||ticket.index>=Capacity' in k

def main():
 assert not (B/'verification.json').exists()
 registration=read(B/'registration.json');source=source_snapshot(R);assert registration['source']==source
 baseline=read(O/'registration.json');read(O/'summary.json')
 gap=read(O/'refusal/raw.json');assert gap['actual_refusal'] and not gap['both_inputs_preserved'] and gap['ready_before']==2 and gap['retained_before']==2 and gap['ready_after']==0 and gap['retained_after']==0
 summary=read(B/'summary.json');read(B/'canonical-summary.json')
 for row in summary['rows']:
  raw=read(row['raw']['path']);out=read(row['outcome']['path']);assert out['exit_code']==0 and not out['timeout'];assert raw['status'].startswith('PASS') or row['id']=='layout'
  if row['id']=='generation':
   assert raw['status']=='PASS_C04_ACTUAL_GENERATION_CREATOR_CONTEXTS'
   assert [c['id'] for c in raw['cases']]==['SG01','SG02','SG03','AS01','AS02','AS03','AS04','CX01'] and all(c['passed'] for c in raw['cases'])
   cases={c['id']:c['detail'] for c in raw['cases']}
   for name in ['SG01','AS01']:assert cases[name]['preallocation_witnesses']==1 and cases[name]['passive_queries']==8 and cases[name]['ordinary_query_allocations']==0
   assert cases['AS04']['both_inputs_preserved'] and cases['AS04']['ready_after']==2 and cases['AS04']['retained_after']==2 and cases['AS04']['actual_same_results_retry'] and cases['AS04']['context_known_before_allocation']
   assert cases['SG02']['foreign_consumer_manager_rejected'] and cases['SG02']['foreign_world_grass_data_retained']
   assert cases['CX01']['ingress_snapshot_value_bytes']>0
   assert out['seconds']<10
   variants=cases['AS03']['actual_variants'];assert [v['mode'] for v in variants]==[0,1,2] and all(v['actual_data_retained'] and v['context_rejected'] for v in variants)
   assert [v['numeric_source_known'] for v in variants]==[1,1,0]
   assert cases['AS04']['ordinary_recovery_allocations']==0
   later=cases['AS04']['second_allocation_refusal'];assert later['earlier_committed']==1 and later['ready_after']==1 and later['retained_after']==1 and later['ordinary_recovery_allocations']==0 and later['actual_same_results_retry']
   held=cases['AS04']['held_result_refusal'];assert held['ready_after_refusal']==8 and held['retained_after_refusal']==8 and held['ordinary_recovery_allocations']==0 and held['same_resident_output_retried'] and held['cold_results_retained_after_retry']==7 and held['queued_resident_preserved']
   layout=cases['CX01']['layout'];assert (layout['state_bytes'],layout['source_bytes'],layout['manager_bytes'],layout['world_bytes'],layout['record_payload_bytes'],cases['CX01']['scope_stack_bytes'])==(40,72,1056,19744,240,24)
 validate_record(read(B/'release-provenance.json'),source,R/'bin/Cubatarium.exe')
 assert ref(B/'tested-Cubatarium.exe')['sha256']==ref(R/'bin/Cubatarium.exe')['sha256']
 old=read(B.parent/'n14-m06-k02-creator-context-r4/registration.json')['source']['files'];new=source['files']
 delta=sorted(k for k in set(old)|set(new) if old.get(k)!=new.get(k))
 expected=['src/Test/TerrainCreatorGenerationContextFixture.h','src/Test/WorldOwnedStorageTest.cpp','src/World/Chunks/ChunkBuffer.h','src/World/Chunks/ChunkLoadScheduler.cpp','src/World/Chunks/ChunkManager.h','src/World/Chunks/ChunkStreamer.h','src/World/Chunks/GenerationColumnSourcePublication.h','src/World/Core/World.h','src/World/Streaming/WorldStreaming.cpp']
 assert delta==sorted(expected),delta
 paths={'scheduler':'src/World/Chunks/ChunkLoadScheduler.cpp','streaming':'src/World/Streaming/WorldStreaming.cpp','buffer':'src/World/Chunks/ChunkBuffer.h','bank':'src/World/Chunks/GenerationColumnSourcePublication.h'}
 sources={k:(R/p).read_text() for k,p in paths.items()}
 for k,p in paths.items():
  ref(R/p);assert (B/'preimages'/p).read_bytes()==(R/p).read_bytes()
 codechecks(sources)
 # Exact projection ensures only the registered scopes/recovery/binding methods
 # changed these production files; allocator ownership/layout fields stay intact.
 for k,p in paths.items():
  before=(O/'preimages'/p).read_text();after=sources[k]
  if k=='bank':
   start=after.index('  bool IsPublished(');end=after.index('private:',start);assert after[:start]+after[end:]==before
  elif k=='buffer':
   start=after.index('  friend class UChunkLoadScheduler;');end=after.index('  friend void EnqueueCooperativePopulate',start);assert after[:start]+after[end:]==before
  elif k=='streaming':
   start=after.index('        {\n          const auto ingress=Streamer?Streamer->GetTerrainIngressSource():TerrainIngressSource{};');end=after.index('        FrameStreamingGenMs',start)
   assert after[:start]+'        world.WorldGen->GenerateColumn(x, z);\n'+after[end:]==before
  else:
   start=after.index('    try\n    {\n      const bool declared=terrainIngress');end=after.index('    States[pending.result.coord].state = ChunkLoadState::Committed;',start)
   assert after[:start]+'    pending.result.buffer.ApplyTo(world);\n'+after[end:]==before
 mutations=[('streaming','BeginTerrainProducerInput','MissingContext'),('scheduler','BeginTerrainProducerInput','MissingContext'),('scheduler','IsGenerationColumnSourceBoundTo','UnboundSource'),('buffer','observer.serial==ticket.serial','true'),('buffer','!owner.owner_before(observer.owner)','true'),('bank','slot.state==State::Known','true'),('scheduler','if(retry->resultSlot)Completed.Push(std::move(*retry));',';'),('scheduler','if(held_result)Completed.Push(std::move(*held_result));',';'),('streaming','ingress.manager==&chunks','true'),('streaming','ingress.owner==Streamer.get()','true')]
 for key,needle,replacement in mutations:
  v=dict(sources);assert needle in v[key];v[key]=v[key].replace(needle,replacement,1)
  try:codechecks(v)
  except AssertionError:pass
  else:raise AssertionError(('reader mutation escaped',key,needle))
 pilot=B.parent/'n14-m06-k02-creator-c04-r1';pr=read(pilot/'registration.json');read(pilot/'summary.json');read(pilot/'canonical-summary.json');validate_record(read(pilot/'release-provenance.json'),pr['source'],pilot/'tested-Cubatarium.exe')
 for p in paths.values():
  if p!='src/World/Streaming/WorldStreaming.cpp':assert (pilot/'preimages'/p).read_bytes()==(R/p).read_bytes()
 ref(R/'docs/streaming/S4_02_M06_K02_CREATOR_C04_CLOSURE_VARIANTS_2026_12_12.json')
 ref(R/'docs/streaming/S4_02_M06_K02_CREATOR_C04_SAME_WORLD_ADDENDUM_2026_12_12.json')
 ref(__file__);ref(R/'docs/streaming/S4_02_M06_K02_CREATOR_C04_APPLY_REFUSAL_ADDENDUM_2026_12_12.json')
 result=dict(status='PASS_C04_ACTUAL_GENERATION_CREATOR_CONTEXTS_ONLY',source_sha256=source['sha256'],references=list(refs.values()),compile_input_delta=delta,actual_cases=8,reader_mutations_rejected=10,original_two_result_loss_observed=True,fixed_same_results_retried=True,context_phases_complete=4,context_phases_total=8,K02_numeric_components_complete=4,K02_complete=False,M06_complete=False,full_S0_S6_complete=False)
 (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps({k:v for k,v in result.items() if k not in ['references','compile_input_delta']}))
if __name__=='__main__':main()
