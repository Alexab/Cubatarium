"""Independent actual C05/I02 install/refusal/edit evidence join."""
import hashlib,json,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c05-i02-prefix-fixed-r3';O=B.parent/'n14-m06-k02-creator-c05-i02-prefix-baseline-r1';refs={}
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
def between(s,a,b):return s[s.index(a):s.index(b,s.index(a))]
def checks(c):
 m=c['manager'];h=c['header'];b=c['buffer'];a=c['air']
 assert 'return inserted.second?map.extract(inserted.first):typename Map::node_type{};' in m
 g=between(m,'UChunk &UChunkManager::GetOrCreateChunk(','\nvoid UChunkManager::ForEachTerrainDataColumn')
 for name in ['field_node','chunk_node','chunk_count_node','terrain_count_node']:assert g.index('auto '+name+'=PrepareTerrainMapNode')<g.index('LoadedAirSlices.erase(air);')
 assert g.index('Chunks.insert(std::move(chunk_node));')>g.index('auto terrain_count_node=PrepareTerrainMapNode')
 i=between(m,'bool UChunkManager::InstallLoadedAirSlice(','\nUChunkManager::TerrainSaveState')
 assert i.index('AbsentLightFieldScan.emplace_back')<i.index('LoadedAirSlices.insert(std::move(air_node));')
 assert 'DecodedTerrainOwner{true,0}' in h and 'found->second.incarnation != 0' in h
 assert b.index('chunks.PrepareDecodedTerrainSlice(chunkCoord)')<b.index('chunks.EnsureChunk(chunkCoord);',b.index('void UChunkBuffer::ApplyToChunk'))
 assert 'catch(...){if(prepared)chunks.CancelPreparedDecodedTerrainSlice(chunkCoord);throw;}' in b
 assert a.index('ownership->PrepareAir(manager,coord)')<a.index('manager.InstallLoadedAirSlice(air, token, current_sequence, cancelled)')
 assert 'catch(...){if(prepared)ownership->FinishAir(manager,coord);throw;}' in a
 assert 'Air.push_back({coord,0});' in a and 'Air.back().incarnation=field->GetIncarnation();' in a

def main():
 assert not (B/'verification.json').exists();s=source_snapshot(R);assert read(B/'registration.json')['source']==s
 summary=read(B/'summary.json');read(B/'canonical-summary.json')
 for row in summary['rows']:
  outcome=read(row['outcome']['path']);raw=read(row['raw']['path']);assert outcome['exit_code']==0 and not outcome['timeout'] and raw['status'].startswith('PASS')
 p=read(B/'prefixes/raw.json');assert p['prefixes']==30 and p['failed_prefixes']==0 and len(p['families'])==4
 assert [f['successful_allocation_count'] for f in p['families']]==[7,7,9,7]
 for f in p['families']:
  assert f['failed_prefixes']==0 and [v['prefix'] for v in f['rows']]==list(range(f['successful_allocation_count']))
  assert all(v['passed'] and v['retry_completed'] and v['air_receipt_consistent'] and v['resident_counter_consistent'] for v in f['rows'])
 assert all(p['pending_decoded_metadata_control'].values())
 layout=p['layout'];base=layout['base'];assert (base['state_bytes'],base['source_bytes'],base['manager_bytes'],base['world_bytes'],base['record_payload_bytes'],layout['air_ownership_bytes'])==(40,72,1056,19744,240,40)
 assert all(layout[k]>0 for k in ['field_node_handle_bytes','air_node_handle_bytes','chunk_node_handle_bytes','decoded_node_handle_bytes','counter_node_handle_bytes'])
 post=read(B/'postinstall/raw.json');assert len(post['cases'])==3 and [v['family'] for v in post['cases']]==[0,1,2]
 for v in post['cases']:assert v['actual_postinstall_refusal'] and v['same_result_retained'] and v['newer_edit_preserved'] and v['original_credit_retired']
 assert [v['air_receipts_before_retry'] for v in post['cases']]==[0,1,1]
 assert post['cases'][0]['physical_after_retry']==0 and post['cases'][1]['physical_after_retry']==0
 assert post['cases'][2]['pending_completion'] and not post['cases'][2]['decoded_authority']
 baseline=read(O/'registration.json');read(O/'summary.json');old=read(O/'refusal/raw.json');assert old['prefixes']==30 and old['failed_prefixes']==15
 assert [f['failed_prefixes'] for f in old['families']]==[3,3,5,4]
 pilot=B.parent/'n14-m06-k02-creator-c05-i02-prefix-fixed-r1';pr=read(pilot/'registration.json');read(pilot/'summary.json');read(pilot/'canonical-summary.json');validate_record(read(pilot/'release-provenance.json'),pr['source'],pilot/'tested-Cubatarium.exe')
 failed=B.parent/'n14-m06-k02-creator-c05-i02-prefix-fixed-r2';read(failed/'registration.json');bad=read(failed/'postinstall/raw.json');assert bad['status']=='FAIL' and len(bad['cases'])==2
 validate_record(read(B/'release-provenance.json'),s,R/'bin/Cubatarium.exe');assert ref(B/'tested-Cubatarium.exe')['sha256']==ref(R/'bin/Cubatarium.exe')['sha256']
 prior=read(B.parent/'n14-m06-k02-creator-c05-recovery-r2/registration.json')['source']['files'];delta=sorted(k for k in set(prior)|set(s['files']) if prior.get(k)!=s['files'].get(k))
 expected=['src/Test/TerrainCreatorIoContextFixture.h','src/Test/TerrainIoInstallSourceFixture.h','src/Test/WorldOwnedStorageTest.cpp','src/World/Chunks/ChunkBuffer.cpp','src/World/Chunks/ChunkManager.cpp','src/World/Chunks/ChunkManager.h','src/World/IO/TerrainSliceLoad.h'];assert delta==sorted(expected),delta
 paths={'manager':'src/World/Chunks/ChunkManager.cpp','header':'src/World/Chunks/ChunkManager.h','buffer':'src/World/Chunks/ChunkBuffer.cpp','air':'src/World/IO/TerrainSliceLoad.h'};c={k:(R/v).read_text() for k,v in paths.items()}
 for k,f in paths.items():ref(R/f);assert (B/'preimages'/f).read_bytes()==(R/f).read_bytes();ref(O/'preimages'/f)
 checks(c)
 # All manager object fields and AIR ownership fields are the original fields.
 before=(O/'preimages'/paths['header']).read_text();marker='  std::shared_ptr<ChunkInputRevisionClock> InputRevision{';assert c['header'][c['header'].index(marker):]==before[before.index(marker):]
 before=(O/'preimages'/paths['air']).read_text();assert between(c['air'],'  struct Receipt','\n};\n')==between(before,'  struct Receipt','\n};\n')
 assert c['air'][c['air'].index('  if (decoded)'):]==before[before.index('  if (decoded)'):]
 # Unrelated manager and buffer methods are exactly preserved.
 before=(O/'preimages'/paths['manager']).read_text();projected=c['manager']
 for a,b in [('bool UChunkManager::InstallLoadedAirSlice(','\nUChunkManager::TerrainSaveState'),('UChunk &UChunkManager::GetOrCreateChunk(','\nvoid UChunkManager::ForEachTerrainDataColumn')]:projected=projected.replace(between(projected,a,b),between(before,a,b),1)
 cut='bool UChunkManager::VisitResidentChunks';projected=before[:before.index(cut)]+projected[projected.index(cut):];assert projected==before
 before=(O/'preimages'/paths['buffer']).read_text();a='void UChunkBuffer::ApplyToChunk(';b='\nstd::optional<LoadedAirSlice>';assert c['buffer'].replace(between(c['buffer'],a,b),between(before,a,b),1)==before
 mutations=[('manager','map.extract(inserted.first)','typename Map::node_type{}'),('manager','auto terrain_count_node=PrepareTerrainMapNode','auto missing=PrepareTerrainMapNode'),('manager','AbsentLightFieldScan.emplace_back','MissingScan.emplace_back'),('header','DecodedTerrainOwner{true,0}','DecodedTerrainOwner{false,0}'),('header','found->second.incarnation != 0','true'),('buffer','chunks.PrepareDecodedTerrainSlice','chunks.NoPreparation'),('buffer','chunks.CancelPreparedDecodedTerrainSlice(chunkCoord);throw;','throw;'),('air','ownership->PrepareAir(manager,coord)','false'),('air','ownership->FinishAir(manager,coord);throw;','throw;'),('air','Air.back().incarnation=field->GetIncarnation();',';')]
 for key,a,b in mutations:
  v=dict(c);assert a in v[key];v[key]=v[key].replace(a,b,1)
  try:checks(v)
  except (AssertionError,ValueError):pass
  else:raise AssertionError(('reader mutation escaped',key,a))
 for f in ['S4_02_M06_K02_CREATOR_C05_I02_INSTALL_TRANSACTION_2026_12_12.json','S4_02_M06_K02_CREATOR_C05_I02_POSTINSTALL_CONTRACT_2026_12_12.json','S4_02_M06_K02_CREATOR_C05_I02_ABSENT_COMPLETION_ADDENDUM_2026_12_12.json']:ref(R/'docs/streaming'/f)
 ref(__file__);result=dict(status='PASS_C05_I02_INSTALL_REFUSAL_AND_EDIT_CONSERVATION_ONLY',source_sha256=s['sha256'],references=list(refs.values()),compile_input_delta=delta,original_prefixes=30,original_failed_prefixes=15,current_failed_prefixes=0,postinstall_cases=3,reader_mutations_rejected=10,layout=layout,C05_cases_complete=2,C05_cases_total=8,context_phases_complete=4,context_phases_total=8,C05_complete=False,K02_numeric_components_complete=4,K02_complete=False,M06_complete=False,full_S0_S6_complete=False)
 (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps({k:v for k,v in result.items() if k not in ['references','compile_input_delta','layout']}))
if __name__=='__main__':main()
