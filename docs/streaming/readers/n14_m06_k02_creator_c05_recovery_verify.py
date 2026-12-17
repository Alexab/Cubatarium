"""Join actual C05/I01 IO packet recovery evidence; not full C05 acceptance."""
import hashlib,json,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c05-recovery-r2';O=B.parent/'n14-m06-k02-creator-c05-baseline-r1';refs={}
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
 assert 'std::size_t return_from = 0;' in s and 'bool pending_slice_marked = false;' in s
 assert s.count('return_from = next_load;')==5
 assert 'AsyncChunkLoadResult &load = completed_loads[next_load++];\n        return_from = next_load - 1;\n        pending_slice_marked = false;' in s
 assert 'pending_slice_marked = true;' in s
 assert '--state.remaining_results;\n        pending_slice_marked = false;\n        return_from = next_load;' in s
 assert 'if (pending_slice_marked)' in s
 assert 'pending->second.demand_id == failed.demandId' in s and 'pending->second.cancellation == failed.cancellation' in s
 assert 'pending->second.consumed_slices.erase(failed.coord);' in s
 assert 'AsyncChunkIo->RequeueLoads(completed_loads.data() + return_from,\n                                  completed_loads.size() - return_from);\n      throw;' in s

def main():
 assert not (B/'verification.json').exists();source=source_snapshot(R);assert read(B/'registration.json')['source']==source
 summary=read(B/'summary.json');read(B/'canonical-summary.json')
 for row in summary['rows']:
  outcome=read(row['outcome']['path']);raw=read(row['raw']['path']);assert outcome['exit_code']==0 and not outcome['timeout'] and raw['status'].startswith('PASS')
  if row['id']=='recovery':
   assert raw['same_results_preserved'] and raw['actual_same_results_retry'] and raw['ordinary_recovery_allocations']==0
   assert (raw['physical_before'],raw['ready_before'],raw['physical_after'],raw['ready_after'],raw['consumed_slices_after'],raw['remaining_results_after'],raw['physical_after_retry'])==(2,2,2,2,0,2,0)
 baseline=read(O/'registration.json');read(O/'summary.json');old=read(O/'refusal/raw.json')
 assert old['actual_geometry_allocation_refusal'] and not old['same_results_preserved'] and (old['physical_before'],old['ready_before'],old['physical_after'],old['ready_after'],old['consumed_slices_after'],old['remaining_results_after'])==(2,2,0,0,1,2)
 # Preserve the strengthened unchanged-production rerun and orchestration failure.
 attempt=B.parent/'n14-m06-k02-creator-c05-recovery-r1';read(attempt/'registration.json');read(attempt/'recovery/outcome.json');again=read(attempt/'recovery/raw.json')
 assert again['status']=='OBSERVED_IO_RESULT_OR_EARLY_ACK_LOSS' and again['ordinary_recovery_allocations']==0
 validate_record(read(B/'release-provenance.json'),source,R/'bin/Cubatarium.exe');assert ref(B/'tested-Cubatarium.exe')['sha256']==ref(R/'bin/Cubatarium.exe')['sha256']
 prior=read(B.parent/'n14-m06-k02-creator-c04-r3/registration.json')['source']['files'];current=source['files'];delta=sorted(k for k in set(prior)|set(current) if prior.get(k)!=current.get(k))
 assert delta==sorted(['src/Test/TerrainCreatorIoContextFixture.h','src/Test/TerrainIoInstallSourceFixture.h','src/Test/WorldOwnedStorageTest.cpp','src/World/Persistence/WorldPersistence.cpp']),delta
 p=R/'src/World/Persistence/WorldPersistence.cpp';ref(p);s=p.read_text();checks(s);assert (B/'preimages/src/World/Persistence/WorldPersistence.cpp').read_bytes()==p.read_bytes()
 before=(O/'preimages/src/World/Persistence/WorldPersistence.cpp').read_text();ref(O/'preimages/src/World/Persistence/WorldPersistence.cpp')
 start=s.index('    std::size_t return_from = 0;');body_start=s.index('    try\n    {\n',start)+len('    try\n    {\n');body_end=s.index('    }\n    catch (...)\n    {\n      if (pending_slice_marked)',body_start);end=s.index('    // Applied and discarded results release credits',body_end)
 body=''.join(line[2:] if line.startswith('  ') else line for line in s[body_start:body_end].splitlines(keepends=True))
 for line in ['      return_from = next_load - 1;\n','      pending_slice_marked = false;\n','        return_from = next_load;\n','      pending_slice_marked = true;\n','      return_from = next_load;\n']:body=body.replace(line,'')
 body=body.replace('''      if (state.remaining_results == 0)
      {
        continue; // This completed owner is waiting for restore/finalization.
      }''','''      if (state.remaining_results == 0)
        continue; // This completed owner is waiting for restore/finalization.''')
 projected=s[:start]+body+s[end:]
 assert projected.split()==before.split(),'original processing,token/cancel/admission/apply/finalization body changed beyond registered recovery'
 fixture=(R/'src/Test/TerrainCreatorIoContextFixture.h').read_text();ref(R/'src/Test/TerrainCreatorIoContextFixture.h')
 for needle in ['credits[n]==v.readCredit.get()','buffers[n]==v.decodedBuffer.get()','cancellations[n]==v.cancellation.get()','recovery.emplace(0)','p.TickAsyncChunkIo(w,2,1000.0)']:assert needle in fixture
 mutations=[('return_from = next_load - 1;','return_from = next_load;'),('pending_slice_marked = true;','pending_slice_marked = false;'),('pending->second.consumed_slices.erase(failed.coord);',';'),('pending->second.demand_id == failed.demandId','true'),('pending->second.cancellation == failed.cancellation','true'),('completed_loads.size() - return_from);','0);'),('--state.remaining_results;\n        pending_slice_marked = false;','--state.remaining_results;\n        pending_slice_marked = true;')]
 for a,b in mutations:
  assert a in s
  try:checks(s.replace(a,b,1))
  except AssertionError:pass
  else:raise AssertionError(('reader mutation escaped',a))
 ref(__file__);ref(R/'docs/streaming/S4_02_M06_K02_CREATOR_C05_IO_PACKET_ADDENDUM_2026_12_12.json')
 result=dict(status='PASS_C05_I01_IO_PACKET_RECOVERY_ONLY',source_sha256=source['sha256'],references=list(refs.values()),compile_input_delta=delta,actual_initial_io_results=2,actual_recovery_allocation_requests=0,actual_same_inputs_retry=True,reader_mutations_rejected=len(mutations),C05_cases_complete=1,C05_cases_total=8,context_phases_complete=4,context_phases_total=8,C05_complete=False,K02_numeric_components_complete=4,K02_complete=False,M06_complete=False,full_S0_S6_complete=False)
 (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps({k:v for k,v in result.items() if k not in ['references','compile_input_delta']}))
if __name__=='__main__':main()
