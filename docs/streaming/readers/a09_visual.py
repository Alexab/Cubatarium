from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a09-visual-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A09_VISUAL_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)

if not __debug__:raise RuntimeError('Assertions required')
from engine_build_provenance import validate_record
from engine_smoke_run import world_fingerprint
from copy import deepcopy
refs=[]
def evidence(path):
 refs.append(ref(path))
 return read(path)
reg=evidence(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r)
assert reg['runner']==ref(Path(spec['preimage']['path']))
for obj in [spec['prior'],*spec['history']]:assert ref(Path(obj['path']))==obj
prior=read(Path(spec['prior']['path']))
assert prior['head']==spec['head'] and prior['status']=='PASS_COMMITTED_A09_GUI' and prior['clean']
assert ref(r/'bin/config.json')==spec['config'] and world_fingerprint(r/spec['world'])==spec['source_world_sha256']
record=evidence(b/'release-provenance.json')
validate_record(record,reg['source'],r/'bin/Cubatarium.exe')
assert record['git_sha']==spec['head']
assert record['command']=='cmake --build build/desktop-msvc --config Release --target Cubatarium --parallel 8'.split()
keys='content_preview_storage object_icon_storage inventory_icon_service_storage creature_item_icon_storage status_catalog_storage shared_visual_source_storage shared_texture_source_storage retained_visual_asset_storage visual_loader_sources skeleton_mesh_construction visual_file_buffers item_scene_traversal'.split()
def snapshot(t,phase):
 assert t['phase']==phase and t['entrypoint']=='flight'
 for k in keys:
  assert t[k]['status']=='PASS' and not t[k].get('whole_runtime_complete',False),(phase,k,t[k]['status'])
 preview,icons,service,items,catalog,models,textures,retained,loaders,mesh,files,scene=[t[k] for k in keys]
 assert all(q['bindings_match'] for q in (preview,icons,service,items))
 assert preview['owners']==icons['owners']==1 and service['factory_owner'] and service['aliases']==3
 assert service['jobs']<=service['job_limit'] and service['pack_buffer_bytes']<=service['pack_buffer_bytes_upper']
 assert service['cpu_bytes']==sum(service[k] for k in ('service_request','path_bytes','manifest_bytes','job_bytes','readback_state_bytes','pack_buffer_bytes'))
 assert catalog['published']==catalog['builtins_ready']==catalog['files_attempted']==(phase!='menu')
 assert (catalog['definitions']>0)==(catalog['table_bytes']>0)==catalog['published']
 assert textures['geometry_shares_creature_storage'] and all(textures[k]['supported'] for k in ('items','creature'))
 assert retained['unmeasured_references']==0
 roles=dict.fromkeys(('cache','world','preview','queue','equipment','viewmodel','diagnostic'),0)
 assert set(retained['assets'])==set('rigid gltf bones items legacy_parts palette item_draw'.split())
 for k,row in retained['assets'].items():
  assert set(row['references'])==set(roles) and row['cached']<=row['references']['cache']
  for name,n in row['references'].items():
   assert n>=0
   roles[name]+=n
  if k in ('gltf','bones','items','rigid'):
   model=models[k]
   assert model['supported'] and model['cpu_bytes']==sum(model[f] for f in ('table_bytes','control_bytes','payload_bytes'))
   assert model['live']==row['cached'],(phase,k,model,row)
 assert set(loaders['loaders'])=={'item','gltf','rigid','skeleton'}
 for l in loaders['loaders'].values():
  assert l['attempts']==l['completed'] and not any(l[k] for k in ('active','unclosed_documents','unsupported_samples'))
 assert files['opened']==files['closed']==files['configured'] and not files['fallback']
 assert not any(files[k] for k in ('unretired_after_close','active_read_buffer_bytes','active_streams'))
 assert files['peak_read_buffer_bytes']==files['peak_open_streams']*files['owned_array_bytes_per_stream']
 assert scene['started']==scene['completed'] and not scene['unsupported'] and not mesh['unsupported']
 return dict(roles=roles,files=files['closed'],definitions=catalog['definitions'],scene=scene['completed'],skeleton=mesh['completed'],queue=retained['queue_bytes'],icons=service['entries'])

def route(k):
 folder=b/k
 manifest=evidence(folder/'route.json')
 assert manifest['source_world_sha256']==spec['source_world_sha256']
 assert manifest['exe_sha256']==record['exe_sha256'] and manifest['git_sha']==spec['head']
 assert not manifest['startup_only'] and manifest['normal_shutdown'] and manifest['record_replay']
 assert '--strict-no-relocation' in manifest['command'] and Path(manifest['command'][1])==r/'tools/flight_sim_run.py'
 env=manifest['diagnostic_environment']
 assert all(env[j]==value for j,value in spec['env'][k].items())
 assert env.get('CUBATARIUM_FORCE_CPU')==('1' if k=='cpu' else None)
 assert not any(key.startswith('CUBA_FLIGHT_QA_') for key in env)
 backend={'cpu':'mesher=cpu_greedy store=cpu_staging cull=cpu_frustum',
          'stock':'mesher=gpu_greedy store=mdi_vertex_pool cull=gpu_frustum'}[k]
 lines=[]
 for log in sorted((folder/'logs').glob('*INFO*')):
  refs.append(ref(log))
  with log.open('rb') as f:
   lines.extend(line.decode(errors='replace').strip().split('[RenderBackend] Bound ')[-1] for line in f if b'[RenderBackend] Bound ' in line)
 assert set(lines)=={backend},lines
 phases={}
 for phase in ('menu','in-game','frame-60','terminal'):
  t=evidence(b/(k+'-domain')/('flight-'+phase+'.json'))
  phases[phase]=snapshot(t,phase)
  for key in ('unmeasured_references','unclosed_documents','bad_asset','missing_factory'):
   bad=deepcopy(t)
   if key=='unmeasured_references':bad[keys[7]][key]=1
   if key=='unclosed_documents':bad[keys[8]]['loaders']['item'][key]=1
   if key=='bad_asset':bad[keys[5]]['items']['cpu_bytes']+=1
   if key=='missing_factory':bad[keys[2]]['factory_owner']=False
   try:snapshot(bad,phase)
   except AssertionError:continue
   raise AssertionError(key)
 assert phases['terminal']['files']>=phases['in-game']['files']>phases['menu']['files']
 assert phases['terminal']['scene']>0 and phases['terminal']['skeleton']>0
 actual=evidence(folder/'flight_sim_report.json')
 assert actual['strict_no_relocation'] and not actual['teleport_cruise']
 assert actual['diagnostic_relocations_after_start']==actual['rider_carry_assignments_after_start']==0
 assert actual['ingame_frames']>=60
 v=evidence(folder/'smoke-verdict.json')
 components=v['components']
 status={name:c['status'] for name,c in components.items()}
 trace=folder/'diagnostic_bot.jsonl'
 refs.append(ref(trace))
 with trace.open(encoding='utf-8') as f:rows=[json.loads(line) for line in f if line.strip()]
 assert len({row['external_position_assignments'] for row in rows})==1
 assert all(not row['rider_carry_position_assignments'] for row in rows)
 replay=evidence(folder/'controller-replay-evidence.json')
 assert replay==components['controller_replay']
 if replay['status']=='PASS':
  assert replay['transcript_sha256']==ref(folder/'diagnostic_bot_replay.jsonl')['sha256']
  assert replay['verifier_sha256']==ref(r/'build/desktop-msvc/Release/diagnostic_flight_replay.exe')['sha256']
 legacy=evidence(folder/'legacy-gates.json')
 assert legacy['process_rc']==0 and not legacy['hang_killed']
 failed={group:[name for name,value in legacy[group].items() if value is False] for group in ('gates','gates_stop')}
 perf,=(folder/'logs').glob('perf*.jsonl')
 refs.append(ref(perf))
 last=[]
 with perf.open('rb') as f:
  for line in f:
   if line.startswith(b'{"kind":"period"'):
    tick=json.loads(line)
    last.append({name:tick[name] for name in ('frame_epoch','focus_cx','focus_cz','focus_missing_mesh','miss_cx','miss_cy','miss_cz','focus_miss_drawable_mesh','focus_miss_satisfying_mesh','miss_witness_age_frames')})
 assert last
 metrics={key:legacy['metrics'].get(key) for key in ('wall_ms_med','post_stop_mesh_missing_max','post_stop_readiness_debt_max','post_stop_visible_black_max','post_stop_focus_visual_terrain_incomplete_max','visual_holes_rate')}
 return dict(tail=last[-5:],metrics=metrics,legacy_pass=legacy['pass'],legacy_failed=failed,backend=backend,phases=phases,aggregate=v['status'],components=status,trace_rows=len(rows),replayed_ticks=replay.get('replayed_ticks'),negative_controls=16)

paths={}
for k,cmd in spec['commands'].items():
 outcome=evidence(b/(k+'.outcome.json'))
 assert outcome['command']==cmd and outcome['source']==reg['source']['sha256']
 assert outcome['config']==spec['config'] and outcome['world']==spec['source_world_sha256']
 assert outcome['log']==ref(b/(k+'.log')) and 0<outcome['seconds']<=spec['timeout_seconds'][k]
 if k=='build':
  assert outcome['exit_code']==0
  continue
 paths[k]=route(k)
 assert outcome['exit_code']=={'PASS':0,'UNTESTED':2,'FAIL':1}[paths[k]['aggregate']]

supp=d/'S4_02_A09_VISUAL_ACTOR_2026_12_13.json'
a=evidence(supp)
assert a['parent']==ref(contract) and a['source']==reg['source']['sha256']
for k,cmd in a['commands'].items():
 out=evidence(b/(k+'.outcome.json'))
 assert out['contract']==ref(supp) and out['source']==a['source'] and out['log']==ref(b/(k+'.log'))
 assert 0<out['seconds']<=a['timeout_seconds'][k]
 if k!='actor':
  assert out['command']==cmd and out['exit_code']==0
  continue
 assert out['command']==[s.replace('{isolated_world}',out['fixture']) for s in cmd]
 assert out['fixture'].startswith('EngineSmoke_') and out['fixture']!=Path(spec['world']).name
 assert out['env']==a['env'] and out['world']==spec['source_world_sha256']
fixture_keys='content_preview_owner object_icon_owner inventory_icon_service_owner inventory_icon_codec_owner creature_item_icon_owner shared_visual_sources shared_texture_sources rigid_model_source retained_visual_assets visual_loader_construction skeleton_mesh_construction visual_file_buffers item_scene_traversal'.split()
ops=evidence(b/'operations.json')
assert ops['status']=='PASS' and ops['query_allocate0'] and not ops['selected_final_live']
for name in fixture_keys:
 item=ops[name]
 assert item['status']=='PASS'
 for key,value in item.items():
  if type(value)==bool:assert value,(name,key)
assert len(fixture_keys)==len(spec['history'])==13
actor=b/'actor'
actual=evidence(actor/'flight_sim_report.json')
assert actual['strict_no_relocation'] and not actual['teleport_cruise'] and actual['diagnostic_relocations_after_start']==0
assert not actual['diagnostic_bot']['enabled'] and actual['world']==out['fixture']
actor_phases={phase:snapshot(evidence(b/'actor-domain'/('flight-'+phase+'.json')),phase) for phase in ('menu','in-game','frame-60','terminal')}
legacy=evidence(actor/'legacy-gates.json')
assert not legacy['hang_killed'] and legacy['process_rc']==0
feet=actor/'feet.jsonl'
nfeet=0
if feet.exists():
 refs.append(ref(feet))
 with feet.open(encoding='utf-8') as f:
  for line in f:
   row=json.loads(line)
   assert row['schema']=='creature-qa-foot-world.v3' and row['species']=='badger'
   assert len(row['feet'])==4 and {foot['bone'] for foot in row['feet']}=={'lower_fl','lower_fr','lower_bl','lower_br'}
   for foot in row['feet']:
    assert foot['sole_points'] and len(foot['surface_points'])==len(foot['surface_skin'])>0
   nfeet+=1

shutdown=evidence(actor/'desktop-normal-shutdown.json')
assert shutdown['status']=='PASS' and shutdown['context_released']
checks=('runtime','startup','route','inspection','controller_replay','build_provenance','route_path','normal_shutdown')
required={k:{name:path['components'].get(name) for name in checks} for k,path in paths.items()}
actor_roles=actor_phases['terminal']['roles']
actor_result=dict(phases=actor_phases,foot_observations=nfeet,legacy_pass=legacy['pass'],exit_code=out['exit_code'],
                  diagnostic_observed=nfeet>0 and actor_roles['diagnostic']>0,viewmodel_observed=actor_roles['viewmodel']>0)
result=dict(paths=paths,required=required,actor=actor_result,fixture_cases=fixture_keys,source=reg['source']['sha256'],refs=refs)

assert all(value=='PASS' for row in required.values() for value in row.values())
for path in paths.values():
 assert path['aggregate']=='UNTESTED' and path['components']['visual']==path['components']['performance']=='UNTESTED'
 assert path['replayed_ticks']>0 and not path['legacy_pass']
 assert path['tail'][-1]['focus_missing_mesh']==path['tail'][-1]['focus_miss_drawable_mesh']==path['tail'][-1]['focus_miss_satisfying_mesh']==1
assert nfeet and actor_result['diagnostic_observed'] and actor_result['viewmodel_observed']
terminal=read(b/'actor-domain/flight-terminal.json')['retained_visual_asset_storage']
actor_result['role_sources']={k:v['references'] for k,v in terminal['assets'].items()}
assert actor_result['role_sources']['gltf']['diagnostic']>0
assert all(actor_result['role_sources'][k]['viewmodel']>0 for k in ('bones','items'))
actor_result['legacy_table_bytes']=terminal['legacy_table_bytes']
actor_result['legacy_failed']=[k for k,v in legacy['gates'].items() if v is False]
assert out['exit_code']==1 and not legacy['pass'] and actor_result['legacy_failed']
result['open']=['W38-W50 incomplete: legacy equipment and viewmodel caches, construction peaks, renderer scratch, appearance/pose, fallback and temporary owner composition','Legacy gate failures retained including end-of-route mesh signal despite drawable/satisfying sampled coordinate. Resolve with phase-matched observations.','S6 visual and performance untested']
verification=dict(status='INCOMPLETE_A09_VISUAL_ROUTES_OBSERVED',result=result)
outpath=b/'verification.json'
if outpath.exists():assert read(outpath)==verification
else:save(outpath,verification)
print(verification['status'],nfeet,{k:path['replayed_ticks'] for k,path in paths.items()})
