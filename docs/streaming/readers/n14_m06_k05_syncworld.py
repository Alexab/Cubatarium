"""Check K05.2 sync relight and direct world domain on the frozen Release sources."""
from pathlib import Path
import json,sys,hashlib,subprocess
r=Path(__file__).resolve().parents[3]
d=r/'docs/streaming'
b=Path(sys.argv[1]).resolve()
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_M06_K05_SYNCWORLD_2026_12_12.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
source=read(b/'registration.json')['source']
assert source_snapshot(r)==source
assert read(b/'unit-build.outcome.json')['exit_code']==0
x=read(b/'execution.json')
assert x['source_sha256']==source['sha256'] and x['source_frozen'] and len(x['unit_routes'])==23
validate_record(read(b/'release-provenance.json'),source,b/'tested-Cubatarium.exe')
refs=[ref(b/name) for name in ['unit-build.outcome.json','unit-build.stdout','execution.json','registration.json','tested-Cubatarium.exe','tested-world_owned_storage_test.exe','release-provenance.json','desktop.outcome.json','execute.py']]
assert refs[5]['sha256']==x['unit_exe_sha256']
for route in x['unit_routes']:
 status=read(b/(route+'.json'))['status']
 assert status.startswith('PASS'),(route,status)
 assert read(b/(route+'.outcome.json'))['exit_code']==0
 refs.extend(ref(b/(route+s)) for s in ['.json','.outcome.json','.stderr','.stdout'])
a=read(b/'admission.json')
assert a['layout']==dict(admission=168,spec=272,snapshot=1152,result=912,world=20072),a['layout']
t=a['transport']
assert t['overflow_targets']==18 and t['completed_targets']==9 and t['reads']<=t['read_bound'] and t['retired']==1 and t['unsupported_preserved'] and t['queries']==8 and not t['allocations']
assert a['returned_transfer_observation']['world_requests']==1
assert read(b/'capture.json')['captures']==30
for name in ['lifecycle','pressure','retirement','domain']:
 assert read(b/(name+'.outcome.json'))['exit_code']==0
 refs.extend(ref(b/(name+suffix)) for suffix in ['.outcome.json','.stderr','.stdout'])
refs.append(ref(b/'async_relight_lifecycle_test.exe'))
line=next(l for l in (b/'lifecycle.stdout').read_text().splitlines() if l.startswith('relight_worker_inputs'))
assert line=='relight_worker_inputs cancelled=3 overlap=6 retired=0 totals_bytes=96 slot_input_bytes=80 PASS',line
assert read(contract)['head']==subprocess.check_output(['git','rev-parse','HEAD'],text=True).strip()
for e in read(contract)['preimages']:
 p=Path(e['path'])
 old=subprocess.check_output(['git','show','HEAD:'+p.relative_to(r).as_posix()])
 if ref(p)==e:
  assert p.read_bytes().replace(b'\r\n',b'\n')==old.replace(b'\r\n',b'\n')
 else:
  assert e['sha256'] in [hashlib.sha256(raw).hexdigest() for raw in [old,old.replace(b'\n',b'\r\n')]]
 refs.append(ref(p))
 if p.name not in ['BoundaryRepairPhysicalIngressFixture.h','World.cpp']:assert ref(p)==e
import ast,re
assert x['status']=='PASS_FROZEN_RELEASE_K05_2_SYNCWORLD'
assert {read(b/(route+'.outcome.json'))['command'][1] for route in x['unit_routes']}=={
 flag for name,flag in ast.literal_eval(next(c for c in read(contract)['commands'] if c.startswith('routes='))[7:])}
assert '100% tests passed, 0 tests failed out of 1' in (b/'ctest.stdout').read_text(encoding='utf-8-sig')
refs.extend([ref(b/'ctest.stdout'),ref(Path(__file__)),ref(contract)])
m04=d/'S4_02_M04_COMMITTED_ACCEPTANCE_2026_12_11.json'
accepted=read(m04)
assert accepted['M04_complete'] and len(accepted['completed_M04_cases'])==8
refs.append(ref(m04))
for name in ['verification','committed_witness']:
 e=accepted[name]
 assert ref(Path(e['path']))==e
 refs.append(e)
stream=r/'src/World/Streaming'
record=(stream/'ColumnRecord.h').read_text()
assert record.count('Records.try_emplace(')==1 and record.count('Records.erase(')==1
assert record.index('Birth.Declare(')<record.index('Birth.Advance(Birth.reserved_nodes)')<record.index('Records.try_emplace(')<record.index('Retirement.Append(')<record.rindex('Birth.ReleaseNode()')
assert record.index('Retirement.Forget(')<record.index('Records.erase(')<record.index('Birth.ReleaseNode()')
assert record.index('Records.clear()')<record.index('Birth.Cleared()')
src=(stream/'ColumnRecordBirthSource.h').read_text()
kinds=src.split('enum class ColumnRecordProducerKind')[1].split('{')[1].split('}')[0].split(',')
kinds=[s.strip() for s in kinds[1:-1]]
rules={}
for cases,api in re.findall(r'((?:case Kind::\w+:\s*)+)return Cell::(\w+);',src):
 for k in re.findall('Kind::(\\w+)',cases):
  assert k not in rules
  rules[k]=api
assert set(kinds)==set(rules) and len(rules)==28
methods={'GetOrCreate':'Raw','NoteFlowIntent':'Intent','SetFlowJobStage':'Stage','PrepareEmerge':'Emerge','SetDesired':'Desired','NotePublishProgress':'Publish','NotePreferKickStall':'Stall','NoteFaceDebt':'FaceDebt','ApplyFaceDebtMask':'FaceMask','ClearFaceDebt':'ClearDebt'}
bindings={}
for e in read(contract)['preimages']:
 p=Path(e['path'])
 if p.suffix!='.cpp':continue
 code=p.read_text(encoding='utf-8-sig')
 for token in re.finditer(r'ColumnRecordProducerKind::(\w+)',code):
  k=token[1]
  prefix=code[max(0,token.start()-280):token.start()]
  if not re.search(r'(?:MakeColumnRecordBirthProducer|MakeRecordBirthProducer|MakeItemBirthProducer|plan_origin)\([^();]*$',prefix):continue
  if k=='WorldEmerge':
   assert 'ColumnRecords.PrepareEmerge(ground_xz, state, origin)' in code[token.end():token.end()+320]
   method='PrepareEmerge'
  else:
   method=re.findall(r'\.('+'|'.join(methods)+r')\(',prefix)[-1]
  assert methods[method]==rules[k],(k,method)
  bindings.setdefault(k,[]).append([p.name,method])
assert set(kinds)==set(bindings),set(kinds)-set(bindings)
birth=read(b/'birth.json')
assert birth['admission']==dict(typed_kinds=28,api_count=11,node_overflow_rejected=True,producer_bytes=128,empty_next_bytes=608)
def cases(route):
 rows=read(b/(route+'.json'))['cases']
 assert all(row['passed'] for row in rows)
 return {row['id']:row['detail'] for row in rows}
parts=cases('birth')
assert len(parts)==5
for api,row in enumerate(parts['D2']['actual_api_rows']):
 assert row['api']==api and row['cold_requests']==1 and row['before_input'] and row['before_declaration'] and not row['hot_requests']
rows=parts['D3']['actual_api_refusals']
assert len(rows)==len(parts['D2']['actual_api_rows'])==11
for api,row in enumerate(rows):
 assert row['api']==api and row['retry_bytes']==912 and row['after_erase_bytes']==608 and row['old_data_retained']
price=parts['D5']
base=accepted['current_fixed_prices']
assert price['world_bytes']==base['world']+8+168+152==20072
assert price['world_coallocated_bytes']==base['coallocated_world']+8+168+152==20088
assert price['fixed_store_source_bytes']==base['source']==344
assert price['record_node_bytes']==price['record_sentinel_bytes']==304
assert len(cases('provenance'))==3 and len(cases('records'))==9 and len(cases('context'))==8
flow=read(b/'flow.json')['cases']
assert len(flow)==19 and all(row['passed'] and row['semantic_source_before_node'] and row['same_input_retry_complete'] for row in flow)
world=read(b/'writers.json')['scenarios']
assert len(world)==8 and all(row['baseline_complete'] for row in world)
assert read(b/'union.json')['retry_union']['passed']
checks=read(b/'prefixes/registration.json')
refs.extend([ref(b/'prefixes/registration.json'),ref(b/'cutoffs.py')])
prior=Path(checks['prior']['path'])
assert ref(prior)==checks['prior']
refs.append(ref(prior))
original=read(prior)['cases']
assert [c['request_sizes'] for c in flow]==[c['request_sizes'] for c in original]
expected=[(key,i,n) for key,rows in [('flow',flow),('world',world)] for i,c in enumerate(rows) for n in range(len(c['request_sizes']))]
assert [(key,i,n) for key,flag,i,n in checks['commands']]==expected
assert sum(key=='flow' for key,i,n in expected)==40
for key,i,n in expected:
 p=b/'prefixes'/f'{key}-{i}-{n}.json'
 row=read(p)
 assert row['status'].startswith('PASS')
 if key=='flow':
  assert row['selected_case']==i and row['selected_prefix']==n and row['passed']
  assert row['same_input_retry_complete'] and row['refusal']['accepted_owner_and_data_preserved'] and row['refusal']['ordinary_refusals']>0
 else:
  assert row['selected_scenario']==i and row['selected_prefix']==n and row['allocation_prefixes']==1 and row['scenarios'][0]['prefixes'][0]['passed']
 refs.append(ref(p))
report=read(b/'context.json')['drain_domain']
assert report['passed'] and report['corner']==4 and report['sync_nodes']==3 and report['allocations']==0
assert [row['requested'] for row in report['rows']]==[-2**31,-1,0,1,2,3,4,2**31-1]
for row in report['rows']:
 n=row['requested']
 probes=min(max(4*n,0),16)
 dispatched=min(max(n,0),probes)
 assert row['probes']==probes and row['calls']==2*(64*4+1)+2*probes+2*dispatched+2*9
derived=read(b/'context.json')['derived_domain']
assert derived['passed'] and derived['allocations']==0 and derived['external_keys']==1
assert [e['n'] for e in derived['rows']]==[-2**31,-1,0,1,17,2**31-1]
for e in derived['rows']:
 n=e['n']
 sticky=min(9,max(2,n//2))
 recovery=min(9,max(0,n))
 assert e['pending_limit']==min(2**31-1,max(64,n*4))
 assert e['sticky']==sticky and e['recovery']==recovery
 assert e['calls']==2*(1+1+recovery+2+6+sticky)+2*(16+12)+1
world_input=read(b/'context.json')['world_domain']
u=world_input
assert u['passed'] and u['allocations']==0 and u['pending']==1
assert u['keys']==u['unfinished']+min(11*11,u['pending'])+2
assert u['visits']==u['keys']*(u['max_y']//16-u['min_y']//16+1)
assert u['calls']==4*u['visits'] and u['bytes']==304*(u['keys']+2)
assert u['joined_calls']==2*(1+1+4+2+6+2)+56+1+3*24 and u['joined_nodes']==1+16+56+24
lines=(b/'height.json').read_text(encoding='utf-8-sig').splitlines()
assert lines[0].startswith("WorldGenPack: loaded 'default'") and lines[1:-1]==['WorldGen: created pipeline flat (pack default)']*4
height=json.loads(lines[-1])
assert height['status']=='PASS'
heights=height['visual_admission_height_ranges']
assert [(e['min_y'],e['max_y']) for e in heights]==[(-48,-33),(-16,-1),(-16,15),(16,47)]
assert all(e['admitted']==e['unfinished']==1 and e['queued'] for e in heights)
for h in heights:
 assert h['keys']==3 and h['visits']==3*(h['max_y']//16-h['min_y']//16+1)
 assert h['bytes']<=h['byte_bound'] and h['byte_bound']%304==0
relit=read(b/'context.json')['relit_domain']
assert relit['passed'] and relit['allocations']==0 and relit['keys']==7 and relit['snapshots']==4
assert relit['dirty']==8 and relit['calls']==4+8+3*7+4*3+3*6 and relit['bytes']==8*304
install=(r/'src/World/Core/MarkRelitInstall.cpp').read_text()
assert install.index('ColumnRelitRecordDomain::Supported(')<install.index('NoteChunkSliceLightCalculationSettled(')
assert install.index('ColumnRelitRecordDomain::PlanSupported(')<install.index('ColumnRecordProducerKind::PlanEntry')
assert 'ColumnRelitRecordDomain::LastBlock(chunk_base_y)' in install
assert 'coord.x != key.x || coord.z != key.y' in install and install.count('in.relit_chunks.push_back(snap)')==1
assert install.count('ExecuteLitApplyPlan(plan, key, ground')==1 and install.count('EnqueueForWorld(')==2
planner=(stream/'RelightInstallPlanner.h').read_text()
assert 'for (const ColumnChunkSnapshot &chunk : in.relit_chunks)' in planner
assert all('chunk.coord' in line or ', coord)' in line for line in planner.splitlines() if 'AppendUniqueCoord(plan.' in line)
gl=[]
rows=read(b/'cpu-planner-execution.json')
assert len(rows)==10
refs.extend([ref(b/'cpu-planner-execution.json'),ref(b/'cpu-planner.py'),ref(stream/'ColumnRelitRecordDomain.h')])
for i,(profile,kind) in enumerate((p,k) for p in ('full','flat') for k in ('current','stale','owned','pending','partial')):
 name='cpu-planner-'+profile+'-'+kind
 report=b/(name+'.json')
 assert rows[i]==dict(command=[str(b/'tested-world_owned_storage_test.exe'),'--relit-planner',kind,profile,'-1',str(report)],exit_code=0,force_cpu='1')
 row=read(report)
 assert row['status'].startswith('PASS_REAL_RELIT_PLANNER') and row['profile']==profile and row['case']==kind and row['prefix']==-1
 assert row['gl']['probed'] and row['gl']['renderer'] and row['gl']['version']
 assert row['source_before_node'] and row['same_input_retry']['complete'] and row['equivalent_birth_unchanged'] and row['consumer']['complete']
 assert row['passive_requests']==0 and row['passive_retained_accounting_unchanged']
 u=row['relit_domain']
 assert u['keys']==1+(kind=='pending') and u['snapshots']==int(kind!='partial')
 assert u['calls']==(19 if kind=='pending' else 3 if kind=='partial' else 10)
 assert u['live_bytes']<=u['bytes']==304*(1+u['keys']+int(profile=='full' and kind=='pending'))
 assert row['record_node_requests']==int(kind!='partial' and not (profile=='full' and kind=='pending'))
 refs.extend(ref(b/(name+suffix)) for suffix in ['.json','.stderr','.stdout'])
 gl.append(dict(profile=profile,case=kind,domain=u,gl=row['gl']))
coordinator=read(b/'coord-00.json')['coordinator_domain']
assert coordinator['allocations']==0 and (coordinator['corner'],coordinator['edge'])==(3,4)
assert [row['cell'] for row in coordinator['rows']]==list(range(14,28))
assert [row['calls'] for row in coordinator['rows']]==[0,0,6,4,6,1,0,1,0,2,5,0,0,0]
assert [row['keys'] for row in coordinator['rows']]==[0,0,1,1,1,1,0,1,0,1,5,0,0,0]
assert all(row['bytes']==304*(row['keys']+1) for row in coordinator['rows'])
callbacks=(stream/'ChunkEmergeCoordinator.cpp').read_text()
assert 'constexpr auto &kFaceNb = ColumnCoordinatorRecordDomain::Horizontal;' in callbacks
assert 'constexpr int kFaceDebtRemeshCap = int(kFaceNb.size());' in callbacks
assert callbacks.count('ColumnRecordProducerKind::Coordinator')>=9
assert 'world.SetColumnEmergeState(ground, ColumnEmergeState::RenderReady)' in callbacks
assert 'executor.SetColumnJobStage(world, col, ColumnJobStage::RenderReady)' in callbacks
assert 'callbacks.Supported(Domain::Slots)' in callbacks
refs.extend([ref(b/'coord-execution.json'),ref(b/'coord.py'),ref(stream/'ColumnCoordinatorRecordDomain.h')])
cache=(r/'src/Render/Mesh/ChunkMeshCache.cpp').read_text(encoding='utf-8')
emerge=(stream/'ChunkEmergeCoordinator.cpp').read_text(encoding='utf-8')
coop=(r/'src/World/Core/WorldCooperativeOps.cpp').read_text(encoding='utf-8')
assert emerge.count('mesh_service.ConsumeGpuApplyBacklog(')==3
assert emerge.count('mesh_service.RebuildDirtyChunksWithStats(')==1 and '/*skip_gpu_consume=*/true' in emerge
assert emerge.count('mesh_service.DrainAsyncMeshResults(')==1
assert 'MeshDeliveryBudget::Passes(create_mesh_warmup)' in coop and 'MeshDeliveryBudget::Warmup(true, budget)' in coop
assert cache.count('MeshDeliveryBudget::Limited(max_count)')==3
assert cache.count('int drain_cap = FinalizeDrain(')==2
# Include definitions and the separate sync-build follow-up sites.
for method,n in [('DrainMeshPublicationNotices',5),('DrainPublishedLightRefresh',4),
                 ('DrainGeometryAwaitingLight',6),('DrainMeshCompletions',4),
                 ('DrainSynchronousMeshDelivery',4),('DrainBakedMeshFollowUp',4)]:
 assert cache.count(method+'(')==n,method
delivery=read(b/'coord-00.json')['delivery_domain']
# 3 consumes + skipped rebuild + async. Charge separate stage keys conservatively.
notices,refresh,awaiting,baked,sync,done=20,16,16,2,2,4+9+12+11
applies=2*(awaiting+sync+done)
pub=notices+baked+applies
calls=pub*(5+6+6)+refresh*6+baked+applies*(4+1+1+6+2)
keys=pub*(5+1+1)+refresh+baked+applies*5
assert delivery==dict(tick_calls=calls,tick_keys=keys,tick_bytes=(keys+1)*304,completions=done,create_notices=32,load_notices=8,entry_notices=12,allocations=0)
refs.append(ref(r/'src/Render/Mesh/PackedQuad.h'))
gpu=read(b/'coord-00.json')['gpu_domain']
packet_sources=[read(b/('coord-%d.json'%i))['gpu_source'] for i in [37,38]]
layout=read(b/'coord-37.json')['pending_gpu_layout']
assert layout['same_fixed_footprint'] and layout['current_bytes']==38872
assert gpu['cap']==256*1024*1024 and gpu['minimum']==layout['current_bytes']+2048*8
assert gpu['packets']==gpu['cap']//gpu['minimum'] and gpu['credit_refusal']
attempts=gpu['packets']*4
assert gpu['passes']==4 and gpu['attempts']==attempts and gpu['finish']==64
assert gpu['calls']==calls+64*attempts and gpu['keys']==keys+25*attempts
assert gpu['bytes']==(gpu['keys']+1)*304
for expected_packets,row in zip([1,0],packet_sources):
 assert row['queued']==expected_packets and row['passes']==expected_packets
 assert row['minimum']==gpu['minimum'] and row['attempts']==expected_packets*gpu['packets']
 assert row['reserved']>=row['minimum']*expected_packets and not row['reads'] and not row['retired']
assert cache.count('MeshGpuPacketBudget::RingLimit(max_count)')==2
assert cache.count('ProcessPendingGpuMeshes(')==5
assert cache.count('++finish_attempts;')==2 and 'finish_attempts < finish_cap * 2' in cache
assert cache.count('PublishGpuDelivery(world, registry')==4
assert cache.index('MeshGpuPacketBudget::Reserve(gpu_bytes)')<cache.index('slot = front ? &PendingGpuApplies.emplace_front()')<cache.index('pending.snapshot = std::move(*result.PendingSnapshot)')
extra=(b/'packet-ctest.stdout').read_text(encoding='utf-8-sig')
assert '100% tests passed, 0 tests failed out of 4' in extra and 'Skipped' not in extra
for test in ['job_admission_lifetime_test','gpu_geometry_light_lifecycle_driver_test','gpu_packed_settings_handoff_driver_test','gpu_packed_publication_notice_driver_test']:
 assert any(test in line and 'Passed' in line for line in extra.splitlines()),test
refs.extend([ref(b/'packet-ctest.stdout'),ref(stream/'ColumnGpuRecordDomain.h'),ref(r/'src/Render/Mesh/MeshGpuPacketBudget.h')])
capture_bounds=read(b/'coord-00.json')['capture_bounds']
assert capture_bounds==dict(drains=1465+5,commits=(1465+5)*8,retries=3*64)
assert cache.count('RetryPendingCaptures(')==4 and cache.count('DrainCaptureWorkerCommits(')==6
assert cache.count('TryAcquireSnapshotForSchedule(')==3
assert cache.count('RequeueSoftDeferHeld();')==1 and 'ticket_refresh < ticket_cap' in cache
cache_h=(r/'src/Render/Mesh/ChunkMeshCache.h').read_text(encoding='utf-8')
assert 'int max_per_frame = 8' in cache_h.split('void DrainCaptureWorkerCommits(')[1].split(');')[0]
assert 'kMaxPendingCaptureSet = UMeshCaptureWorker::kMaxOutstanding' in cache_h
assert 'PendingCaptureSet_.size() + PendingCaptureReady_.size() >= kMaxPendingCaptureSet' in cache
schedule=read(b/'coord-00.json')['schedule_domain']
schedule_inputs=[read(b/('coord-%d.json'%i))['schedule_inputs'] for i in [37,38]]
assert schedule['passes']==[300,300,4,1,300,4,256,300,300,300,12,0,0,50,8]
assert schedule['resident']==901 and schedule['create_builds']==64
assert [schedule[k] for k in ['prune','attempts','rebuild']]==[608,1465,12]
assert schedule['calls']==gpu['calls']+608*4+1465*(4+1)+12*(4+1+1+18+62)
assert schedule['keys']==gpu['keys']+608+1465*2+12*(3+8+24)
assert schedule['bytes']==304*(schedule['keys']+1)
for row in schedule_inputs:
 assert len(row['passes'])==15 and sum(row['passes'][2:10])==row['attempts']>0
 assert row['passes'][10:13]==[0,0,1]
for phase in ['Enter','Prune','Snapshot','First','Rear','Remesh','Stale','Priority','Ray','Forward','Sync','Visible','Immediate','Deferred','Held']:
 assert cache.count('Pass::'+phase+',')==1,phase
assert cache.count('try_schedule(it,')==7
assert cache.count('TryRebuildSynchronousChunk(world, registry,')==3
assert cache.count('schedule_remesh_snapshot_slice();')==1
walk=cache.split('MeshRebuildTickStats UChunkMeshCache::RebuildDirtyChunksWithStats(')[1].split('void UChunkMeshCache::ResetImmediateMeshStats')[0]
assert walk.count('_walk.Next()')==6
assert walk.count('HoldSoftDeferFirstMesh(')==5 and walk.count('NoteFaceDebtOverlayMask(')==2
extra=(b/'schedule-ctest.stdout').read_text(encoding='utf-8-sig')
assert '100% tests passed, 0 tests failed out of 12' in extra and 'Skipped' not in extra
for test in ["miss_first_mesh_class_test","sync_mesh_dirty_progress_test","mesh_soft_defer_hold_admission_test","mesh_cpu_lifecycle_handoff_test","mesh_dirty_handoff_test","stale_mesh_dirty_handoff_test","mesh_boundary_repair_notice_test","mesh_orphan_first_repair_test","mesh_enter_rejected_cpu_repair_test","mesh_capture_policy_refusal_test","mesh_capture_allocation_refusal_test","mesh_capture_worker_handoff_test"]:
 assert any(test in line and 'Passed' in line for line in extra.splitlines()),test
refs.extend([ref(b/'schedule-ctest.stdout'),ref(r/'src/Render/Mesh/MeshScheduleBudget.h')])
install=read(b/'relight.json')['install_domain']
stale_install=read(b/'ids.json')['stale_install']
assert stale_install==dict(examined=1,rejected=1,plans=0)
assert install['examined']==install['ready']==install['returned']==install['positions']==install['grounds']==1
n=install['targets']
assert 0<install['outputs']<=n and install['plans']<=1 and not install['allocations']
assert install['boundary']==6*n and install['frontier']==1
assert install['calls']==27*n+16 and install['keys']==8*n+2
assert install['nodes']==install['previous']+install['keys'] and install['bytes']==304*(install['nodes']+1)
world_source=(r/'src/World/Core/World.cpp').read_text(encoding='utf-8')
drain_source=world_source.split('int UWorld::DrainAsyncRelightResults(int')[1].split('void UWorld::DrainAsyncRelightResults()')[0]
assert drain_source.index('++examined;')<drain_source.index('if (reject_stale)')<drain_source.index('struct ApplyPreparation')<drain_source.index('Install::observer->Plan(')<drain_source.index('MarkRelitChunksForMesh(relit_coords')
assert drain_source.count('DrainCompleted(/*max_per_frame=*/1)')==1 and drain_source.count('MarkRelitChunksForMesh(')==1
extra=(b/'install-ctest.stdout').read_text(encoding='utf-8-sig')
assert '100% tests passed, 0 tests failed out of 6' in extra and 'Skipped' not in extra
for test in ["relight_result_install_test","relight_install_planner_test","air_relight_install_test","pending_light_coverage_test","async_relight_resize_test","async_relight_overflow_refusal_test"]:
 assert any(test in line and 'Passed' in line for line in extra.splitlines()),test
refs.extend([ref(b/'install-ctest.stdout'),ref(stream/'ColumnRelightInstallDomain.h')])
phase=read(b/'coord-00.json')['phase']
# 3x3 interest, 4 pending probes, 1 dispatch, 4 intent kinds, 64 replay keys.
assert phase['increments']==[0,19+2*(16+12)+24,1+4+9,schedule['keys'],0],phase
assert phase['attempts']==[0,19+75+1+3*24,257+265+1+10+9,schedule['calls'],0],phase
retained=phase['after_birth']
assert retained['retained']==1 and retained['bytes']==304*(retained['keys']+2)
assert phase['keys']==sum(phase['increments']) and phase['calls']==sum(phase['attempts'])
assert phase['nodes']==phase['keys']+phase['previous'] and phase['bytes']==304*(phase['nodes']+1)
assert phase['allocations']==0
entry=read(b/'relight.json')['entry_passes']
assert [row['examined'] for row in entry]==[1,0] and entry[0]['prior']==install['previous']>0
assert entry[1]['prior']==entry[0]['live'] and entry[0]['keys']==3*install['keys']
assert all(row['prior']+row['keys']==row['bound']>=row['live'] for row in entry)
assert world_source.count('ColumnRelightInstallDomain::ForEntry([&]')==2
assert world_source.count('DrainAsyncRelightResults(apply_budget,')==2
assert 'for (int pass = 0; pass < ColumnStreamingDriver::EntryPasses; ++pass) drain();' in (stream/'ColumnRelightInstallDomain.h').read_text()
refs.append(ref(stream/'ColumnRecordPhase.h'))
driver=read(b/'coord-00.json')['driver']
rounds=driver['rounds']
assert len(rounds)==2 and driver['prefix']==1
assert [row['before'] for row in rounds]==[1,2] and [row['after'] for row in rounds]==[2,3]
assert driver['nodes']==1+sum(row['keys'] for row in rounds)
assert driver['calls']==sum(row['calls'] for row in rounds)
assert driver['bytes']==304*(1+driver['nodes'])
assert driver['max_attempts']==22*(2**31-1) and driver['min_attempts']==26 and driver['entry_drains']==2**31+1
driver_header=stream/'ColumnStreamingDriver.h'
refs.append(ref(driver_header))
header=driver_header.read_text()
assert 'CooperativeApply = 48' in header and 'TickApply = 20' in header and 'EntryPasses = 2' in header
assert 'int64_t(pending) + inflight' in header and 'applying != 0 || queued != 0' in header
def body(src, signature):
 start=src.index(signature)
 return src[start:src.index('\n}',start)]
normal=body((r/'src/World/Core/WorldViewBinding.cpp').read_text(encoding='utf-8-sig'),'void UWorld::TickWorldStreamingPhase(')
gate=body(world_source,'void UWorld::TickEnterGateMeshDrain(')
warm=body(world_source,'void UWorld::TickEnterStreamingWarmup(')
frame=body(world_source,'void UWorld::TickEnterWarmupDrainFrame(')
for route in [normal,gate,warm]:
 assert route.count('TickAsyncChunkSystems();')==route.count('TickMeshEmerge();')==1
 assert route.index('TickAsyncChunkSystems();')<route.index('TickMeshEmerge();')
for route in [gate,warm]:
 assert route.count('ColumnStreamingDriver::Run(iteration_budget,')==1
assert 'TickEnterGateMeshDrain(std::max(1, iteration_budget));\n    return;' in warm
assert 'ColumnStreamingDriver::HasGpuWork(' in frame and frame.count('MeshService->DrainPendingGpuMeshes(')==1
assert frame.count('TickEnterGateMeshDrain(')==1
tick_source=body(world_source,'void UWorld::TickAsyncChunkSystems(')
assert tick_source.count('DrainAsyncRelightResults(')==1
assert 'ColumnStreamingDriver::BaseApply(' in tick_source and 'moving ? 12 : ColumnStreamingDriver::TickApply' in tick_source
assert 'world.DrainAsyncRelightResults(ColumnStreamingDriver::CooperativeApply,' in coop
assert coop.count('world.TickEnterFovLitPass(')==2
app=(r/'src/App/Application.cpp').read_text(encoding='utf-8-sig')
assert app.count('World->TickEnterFovLitPass(')==app.count('World->TickEnterStreamingWarmup(')==1
assert app.count('World->TickEnterWarmupDrainFrame(')==2
worker=(r/'src/Render/Mesh/MeshCaptureWorker.h').read_text(encoding='utf-8-sig')
assert 'kMaxOutstanding = 64;' in worker
commit_capture=body(cache,'void UChunkMeshCache::CommitCompletedCapture(')
retry_capture=body(cache,'int UChunkMeshCache::RetryPendingCaptures(')
cpu_capture=body(cache,'MeshEnqueueResult UChunkMeshCache::TryScheduleCpuMesh(')
assert 'PendingCaptureSet_.size() + PendingCaptureReady_.size() >= kMaxPendingCaptureSet' in cache
assert cache.count('PendingCaptureReady_.try_emplace(')==1
assert commit_capture.index('PendingCaptureReady_.try_emplace(')<commit_capture.index('CaptureStore.TryCommitRetaining(')<commit_capture.rindex('PendingCaptureSet_.erase(pending)')
assert retry_capture.count('DrainCaptureWorkerCommits(')==retry_capture.count('TryScheduleCpuMesh(')==1
assert 'for (const auto &entry : PendingCaptureReady_)' in retry_capture
assert cpu_capture.count('AsyncBuilder->EnqueueDetailed(')==1
for snippet in [commit_capture,retry_capture,cpu_capture]:
 assert not any(term in snippet for term in ('ColumnRecords','ColumnRecordProducer','PublishGpuDelivery(','CommitGpuMeshResult(','GetEmergeCoordinator('))
direct=read(b/'coord-00.json')['direct_control']
def direct_limits(row, cells, slices):
 candidates=cells*slices
 assert cells>0 and slices>0
 assert row['lanes']==[32,3*candidates,16,2*4,8,2,12*7,1,candidates],row
 assert row['keys']==sum(row['lanes']) and row['calls']==3*row['keys']
direct_limits(direct,25,4)
assert direct['bytes']==304*(direct['before']+direct['keys']+1)
assert direct['submitted']==direct['missing']==direct['retired']==direct['retained']==1
prior=d/'S4_02_M06_K05_DIRECT_PROGRESS_2026_12_12.json'
refs.append(ref(prior))
comparison=read(prior)['comparison']
assert comparison['default']['status']=='FAIL' and comparison['cpu']['status'].startswith('PASS')
idle_control=read(b/'coord-00.json')['idle']
assert idle_control==dict(min=-2**31,max=2**31-1,normal=[-64,47],retained=True)
refs.append(ref(stream/'IdleLightBand.h'))
for name in ['DrainIdleFocusPendingLight','DrainIdleFocusPendingLightSync']:
 section=body(world_source,'int UWorld::'+name+'(')
 for method in ['Read','Distance','ShortRange']:
  assert section.count('IdleLightBand::'+method+'(')==1
 assert 'std::abs(key.' not in section and 'focus_ground_horiz.y * CHUNK_SIZE' not in section
approach=[]
for name in ['approach','approach-missing','approach-active','full']:
 path=b/(name+'.json')
 result=read(path)
 outcome=read(b/(name+'.outcome.json'))
 assert outcome['exit_code']==0 and outcome['forced_cpu']==(None if name=='full' else '1')
 assert result['case']==('approach' if name=='full' else name) and result['status'].startswith('PASS')
 assert result['prefix']==-1 and not result['ordinary_refusals'] and result['branch_gate']
 assert result['gl']['probed'] and result['after']['independent_record_preserved']
 w=result['publication_inputs']
 assert w['forced_cpu']==(name!='full') and w['lit_gate']==(name=='full')
 if name=='approach-missing':
  assert result['consumer']['expected_pending'] and not result['consumer']['synthetic_completion']
 else:
  assert result['consumer']['target_current'] and result['consumer']['target_publication']>result['before']['target_publication']
 if name=='full':
  proof=result['full']
  assert not proof['prior'] and not proof['settled_before'] and proof['settled']
  assert proof['peer'] and proof['inputs'] and proof['reads']>0 and proof['recorded']==proof['outputs']==1
  assert result['after']['west_incarnation']==result['transient_witness']['attempted_peer']
 if name=='approach-active':
  active=result['active']
  assert active['solid'] and active['actual'][0]>0
 for row in [result['direct_flow']]+([active] if name=='approach-active' else []):
  direct_limits(row,row['cells'],row['slices'])
  assert row['nodes']>=row['keys'] and row['bytes']==304*(row['nodes']+1)
  assert len(row['actual'])==9 and all(0<=n<=cap for n,cap in zip(row['actual'],row['lanes']))
  approach.append(row)
 refs.extend([ref(path),ref(b/(name+'.outcome.json')),ref(b/(name+'.stderr')),ref(b/(name+'.stdout'))])
direct_tick=body(emerge,'void UChunkEmergeCoordinator::TickMeshEmerge(')
assert direct_tick.count('Direct::Submit(')==50 and '.EnqueueForWorld(' not in direct_tick
for group,num in zip(['Single','Ownership','Escape','Immediate','Neighbor','Carve','Isolated','First'],[32,3,2,2,1,1,7,2]):
 assert direct_tick.count('Direct::Submit(Direct::'+group+',')==num,group
assert direct_tick.count('Direct::Note(Direct::VoidNote)')==direct_tick.count('world.EnqueueVoidDarkColumnRelightNote(col)')==1
assert direct_tick.count('pin_isolated_miss(')==12 and direct_tick.count('try_carve_hole(')==2
assert direct_tick.count('apply_ownership(')==1 and direct_tick.count('run_list(')==2
assert 'const int cells = repair_focus->cells;' in direct_tick and direct_tick.count('cands.push_back(cand);')==1
assert 'for (int idx = 0; idx < cells; ++idx)' in direct_tick and 'for (int cy = cy0; cy <= eff_cy1; ++cy)' in direct_tick
assert 'stuck_escape_fm_budget, Direct::EscapeCap' in direct_tick
assert direct_tick.count('--stuck_escape_fm_budget;')==4 and direct_tick.count('++immediate;')==1
assert 'if (immediate >= kMaxImmediate || !immediate_budget_ok())' in direct_tick
assert 'if (dx == 0 && dz == 0)' in direct_tick
assert direct_tick.count('enqueue_first_mesh_column(')==2
assert direct_tick.count('DrainIdlePendingLight(')==2 and direct_tick.count('flush_drain_idle();')==1
idle=body(world_source,'int UWorld::DrainIdleFocusPendingLight(')
sync_idle=body(world_source,'int UWorld::DrainIdleFocusPendingLightSync(')
assert 'Persistence->EnqueueTerrainColumnRelight(' in idle and 'RelightTerrainColumn(' not in idle
assert 'return DrainIdleFocusPendingLight(' in sync_idle and sync_idle.count('RelightTerrainColumn(')==1
flow_code=(stream/'ColumnFlowExecutor.cpp').read_text(encoding='utf-8-sig')
assert body(flow_code,'bool UColumnFlowExecutor::ForgetColumnWork(').count('records.SetFlowJobStage(column, ColumnJobStage::Absent,')==1
store_impl=(stream/'ColumnRecord.h').read_text()
assert 'stage == ColumnJobStage::Absent && !Find(column)' in store_impl
stream_impl=(stream/'WorldStreaming.cpp').read_text(encoding='utf-8-sig')
assert stream_impl.count('flow.ForgetColumnWork(')==2 and stream_impl.count('retire_record(column);')==2
assert 'size_t remaining = count();' in stream_impl and 'remaining -= keys.size();' in stream_impl
refs.append(ref(stream/'ColumnDirectFlow.h'))
sync_results=[]
setup=r/'src/Test/Native/CoordinatorPhysicalWriterCases.h'
fixture=r/'src/Test/BoundaryRepairPhysicalIngressFixture.h'
assert 'world.EnterLitGateActive=true;' in body(setup.read_text(),'static void Install(UWorld &world)')
assert 'CoordinatorPhysicalWriterProbe::Install(w);' in fixture.read_text()
assert 'w.RelightTerrainColumn(0,0,-64,47,true,true,true);' in fixture.read_text()
refs.append(ref(setup))
for mode in ['flat','full']:
 name='sync-'+mode
 path=b/(name+'.json')
 result=read(path)
 outcome=read(b/(name+'.outcome.json'))
 assert outcome['exit_code']==0 and outcome['forced_cpu']==(None if mode=='full' else '1')
 assert result['case']=='approach-sync' and result['status'].startswith('PASS') and result['branch_gate']
 assert result['gl']['probed'] and result['consumer']['target_current']
 assert result['publication_inputs']['lit_gate']==(mode=='full')
 row=result['sync']
 assert row['full']==(mode=='full') and row['drained']==int(mode=='full')
 # The entry sky pass adds the surrounding 3x3 stack to Flat.
 assert row['sections']==(9*7 if mode=='flat' else 121*(4+8)),row
 assert row['keys']==row['sections']+2 and row['calls']==6*row['sections']+16
 assert 0<row['chunks']<=row['sections'] and row['before']==row['retained']
 assert row['nodes']==row['retained']+row['keys'] and row['bytes']==304*(row['nodes']+1)
 assert row['after']<=row['nodes'] and row['declarations']<=row['calls']
 expected_direct=dict(maintenance=32*12,repair=9*(7+3+81),repair_jobs=2*(7+3+81),begin=3*6,place=3,sky=4*9)
 assert result['world_direct']==expected_direct
 sync_results.append(row)
 refs.extend([ref(path),ref(b/(name+'.outcome.json')),ref(b/(name+'.stderr')),ref(b/(name+'.stdout'))])
world_pass=stream/'ColumnWorldPass.h'
refs.append(ref(world_pass))
terrain=body(world_source,'void UWorld::RelightTerrainColumn(')
assert terrain.index('ColumnWorldPass::Sync(')<terrain.index('NotePendingLightBeforeMesh(')<terrain.index('RelightColumnWithFrontier(')<terrain.index('watch->chunks = relit_chunks.size()')<terrain.index('MarkRelitChunksForMesh(')
assert 'std::find(relit_chunks.begin()' in terrain
assert world_source.count('GetColumnFlowExecutor().EnqueueForWorld(')==6
for signature,producer,count in [('int UWorld::ClearPendingLightAfterMeshCommitted(\n','Maintenance',1),('int UWorld::RepairEnterLitSnapshotFullyDarkRemesh()','Repair',2),('void UWorld::BeginEnterLitGate()','Begin',2),('bool UWorld::AddObject(','Placement',1)]:
 segment=body(world_source,signature)
 assert segment.count('ColumnWorldPass::Note(ColumnWorldPass::Source::'+producer+');')==segment.count('EnqueueForWorld(')==count
 if producer=='Maintenance':
  assert segment.count('ChunkRepairHorizontalDistance(')==2 and segment.count('std::min(kColumnLightMaintenanceVisits,')==2
 if producer=='Repair':
  assert segment.count('schedule_col(')==3 and 'EnterLitDebtSnapshot.size()' in segment and 'EnterVisualGateCtrl.Items().size()' in segment
 if producer in ['Begin','Repair']:
  assert 'RepairBlockBandLower(sea,' in segment and 'RepairBlockBandUpper(sea,' in segment and 'origin->x, origin->z' in ' '.join(segment.split())
lighting=r/'src/World/Lighting'
solver=(lighting/'ChunkLighting.cpp').read_text(encoding='utf-8-sig')
assert 'kRelightFrontierIterationsFull = 4;' in (lighting/'ChunkLighting.h').read_text()
assert 'for (int iter = 0; iter < frontier_iterations; ++iter)' in solver and 'relit_set.insert(frontier.begin(), frontier.end())' in solver
collect=body(solver,'void CollectColumnChunkCoords(')
assert all(('for (int '+axis+' = -1; '+axis+' <= 1;') in collect for axis in ['dx','dz'])
assert 'kRelightFrontierIterationsFull' in body(solver,'void RelightColumnWithFrontier(')
assert 'coord(base.x, cy, base.z)' in body((lighting/'FlatLightingPipeline.cpp').read_text(encoding='utf-8-sig'),'void UFlatLightingPipeline::RelightColumnWithFrontier(')
events=[]
runs=read(b/'coord-execution.json')
assert len(runs)==52
for i in range(-1,51):
 name=f'coord-{i+1:02d}'
 report=b/(name+'.json')
 mode=('source-contexts' if i==-1 else 'physical-writer' if i in (2,5,6,7,8) else 'record-writers-case' if i<36 else 'pipeline-writer' if i<38 else 'coverage-writer')
 command=[str(b/'tested-world_owned_storage_test.exe'),'--column-coordinator-'+mode]+([] if i<0 else [str(i),'-1'])+[str(report)]
 assert runs[i+1]==dict(command=command,exit_code=0,force_cpu=None if i==36 else '1')
 row=read(report)
 assert row['status'].startswith('PASS'),name
 refs.extend(ref(b/(name+suffix)) for suffix in ['.json','.stderr','.stdout'])
 if i<0:
  assert len(row['cases'])==6 and all(c['passed'] for c in row['cases'])
  continue
 assert row['selected_case']==i and row['selected_prefix']==-1
 u=row['record_domain']
 assert u['installed']==(i!=3)
 calls=0 if i in (3,12,20,28) else 4 if i<5 else 6 if i<9 or i==37 else 1 if i<36 else 2 if i==36 else 5
 assert u['calls']==calls and u['keys']==(5 if i>=38 else int(calls!=0)),(i,u)
 assert u['bytes']%304==0 and (i==3 or u['bytes']>=304*(1+u['keys']))
 if mode=='record-writers-case':
  assert row['passed'] and row['data_preserved'] and row['hot_source_preserved'] and row['mask_union_preserved']
  assert row['observed_node_requests']==row['expected_cold_nodes']<=u['keys']
 else:
  assert row['gl']['probed'] and row['gl']['renderer']
  if i>=38:assert row['consumer']['complete'] and row['hot_birth_preserved']
  if i==36:
   g=row['gl']
   assert g['compute'] and g['ssbo'] and not g['force_cpu'] and not g['query_error'] and g['max_compute_invocations']>0 and g['max_ssbo_bindings']>0
  if i==37:assert row['gl']['force_cpu']
 events.append(dict(id=i+1,mode=mode,domain=u))
refs.extend([ref(b/'height.json'),ref(stream/'ColumnWorldRecordDomain.h')])
w=(r/'src/World/Core/World.cpp').read_text(encoding="utf-8-sig")
focus=w.split('int UWorld::AdmitUnfinishedVisualDemand(')[1].split('void UWorld::KickUnfinishedVisualRemesh')[0]
assert 'keys(raw_keys.begin(), raw_keys.end())' in focus and focus.count('keys.push_back(')==2
assert 'ColumnWorldRecordDomain::ForwardSlots' in focus and 'ColumnWorldRecordDomain::Approach' in focus
assert 'selected_candidate_indices.size() < outer_slots' in focus
assert focus.count('ColumnRecordProducerKind::WorldFocusRepair')==focus.count('NotePendingLightBeforeMesh(')==1
assert 'for (int cy = cy0; cy <= cy1; ++cy)' in focus and 'for (int cy : ys)' in focus
assert 'std::abs(cx - focus_g.x)' not in focus and '(cy + 1) * CHUNK_SIZE - 1' not in focus
emerge=w.split('void UWorld::SetColumnEmergeState(')[1].split('void UWorld::MaintainChunkRenderDemandStore')[0]
assert emerge.index('PrepareEmerge(')<emerge.index('SetEmerge(')<emerge.index('WorldRenderReady')
pending=w.split('void UWorld::NotePendingLightBeforeMesh(')[1].split('bool UWorld::TryNotePendingLightBeforeMesh(')[0]
assert pending.index('SetColumnEmergeState(ground, ColumnEmergeState::Lighting)')<pending.index('WorldPending')
note=w.split('void UWorld::EnqueueVoidDarkColumnRelightNote(')[1].split('bool UWorld::HasCurrentNoSurfaceProof')[0]
assert note.count('TryNotePendingLightBeforeMesh(')==1 and 'RepairChunkBlockOrigin(' in note
settled=w.split('bool UWorld::QueueSettledDrawGateMeshRepair(')[1].split('bool UWorld::IsSettledDrawGateMeshRepairPending')[0]
assert settled.index('WorldSettledRepair')<settled.index('SetColumnEmergeState(')
pressure=flow[13]['consumer']
assert pressure['default_capacity']==1024 and pressure['replay_upper']==256
assert pressure['predecessor_nodes']==1026 and pressure['partial_only_transferred_kinds_cleared']
assert pressure['all4_transferred'] and pressure['remaining_generation']>pressure['first_generation']
assert flow[14]['consumer']['actual_drained']==1 and flow[18]['consumer']['actual_drained']==0
assert flow[18]['consumer']['deferred_ticket_generation']>flow[18]['consumer']['old_ticket_generation']
code=(stream/'ColumnFlowExecutor.cpp').read_text()
tick=code.split('void UColumnFlowExecutor::TickDerived(')[1].split('void UColumnFlowExecutor::DrainIdlePendingLight')[0]
assert tick.count('ColumnFlowRecordDomain::PendingLimit(recover_n)')==tick.count('ColumnFlowRecordDomain::StickyLimit(recover_n)')==1
assert tick.count('EnqueueVoidDarkRelightTickets(')==2 and tick.count('EnqueueVisibleBlackRepairTickets(')==3
assert tick.count('EnqueueStickyStaleRepairTickets(')==1 and tick.count('world.EnqueueVoidDarkColumnRelightNote(')==2
assert tick.count('Enqueue(')==8 and tick.count('ChunkRepairHorizontalDistance(')==2
assert 'recover_n * 4' not in tick and 'ColumnInterestDomain::Read(fg, kRingScan)' in tick
assert code.count('ColumnInterestDomain::Read(focus_ground,focus_radius)')==2
assert 'ColumnFlowRecordDomain::ProbeBudget(n)' in code
assert 'CollectKeysAfter(intent_cursor_, ColumnFlowRecordDomain::ReplayKeys, keys)' in code
drain=code.split('int UColumnFlowExecutor::DrainBudget(')[1].split('void UColumnFlowExecutor::TickDerived')[0]
assert drain.index('FlushPromoteRequest();')<drain.index('ReplayAdmissionIntents(world)')<drain.index('SchedulerState.PeekOne(work)')<drain.index('records.NoteFlowIntent(work')<drain.index('SchedulerState.DrainOne(work)')<drain.index('AdvanceColumn(world')<drain.index('restore_intent();')<drain.index('TransferToScheduler(world, item)')
assert '100% tests passed, 0 tests failed out of 1' in (b/'scheduler.stdout').read_text(encoding='utf-8-sig')
refs.extend([ref(b/'scheduler.stdout'),ref(stream/'ColumnFlowRecordDomain.h'),ref(b/'tested-column_flow_scheduler_test.exe')])
save(b/'verification.json',dict(references=refs,domain=read(b/'context.json')['drain_domain'],derived=derived,world_input=world_input,heights=heights,gl=gl,relit=relit,coordinator=coordinator,delivery=delivery,gpu_domain=gpu,packet_sources=packet_sources,schedule=schedule,capture_bounds=capture_bounds,schedule_inputs=schedule_inputs,sync_results=sync_results,world_direct=expected_direct,full=proof,active=active,idle_control=idle_control,comparison=comparison,direct=direct,approach=approach,driver=driver,phase=phase,entry=entry,install=install,stale_install=stale_install,events=events,pressure=pressure,cutoffs=len(expected),source_sha256=source['sha256'],routes=x['unit_routes'],physical=line,layout=price,bindings=bindings,admission=birth['admission']))
print('verified',len(refs),len(bindings),price)
