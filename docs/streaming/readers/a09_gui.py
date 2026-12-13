from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a09-gui-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A09_GUI_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)

if not __debug__:raise RuntimeError('Assertions required')
from copy import deepcopy
def bound(obj):
 path=Path(obj['path'])
 assert ref(path)==obj
 return read(path)
reg=read(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r) and reg['source']['sha256']==spec['source']
prior=bound(spec['prior'])
assert prior['head']==spec['head'] and prior['status']=='PASS_COMMITTED_A09_IO' and prior['clean']
native=bound(spec['native'])
assert native['status']=='PASS_COMMITTED_A09_WORLDS' and native['clean']
assert subprocess.check_output(['git','diff','--name-only',native['head'],spec['head'],'--','src','tools','CMakeLists.txt'],text=True).splitlines()==[spec['delta']]
doc=bound(native['receipt'])
assert doc['verification']==native['verification']
previous=bound(doc['verification'])['result']
old=bound(doc['provenance'])['source']
assert old['sha256']==previous['source']
current=reg['source']['files']
assert {k for k in set(current)|set(old['files']) if current.get(k)!=old['files'].get(k)}=={spec['delta']}
def reuse(name):
 obj,=[v for v in previous['refs'] if Path(v['path']).name==name]
 return bound(obj)
refs=[ref(b/'registration.json')]
reports={}
for k,cmd in spec['commands'].items():
 path=b/(k+'.outcome.json')
 outcome=read(path)
 refs.append(ref(path))
 assert outcome['command']==cmd and outcome['source']==reg['source']['sha256']
 assert 0<outcome['seconds']<=spec['timeout_seconds'][k] and outcome['exit_code']==0
 assert outcome['exe']==ref(r/spec['commands']['operations'][0]) and outcome['log']==ref(b/(k+'.log'))
 if k!='build':
  assert cmd[-1]==outcome['report']['path']
  reports[k]=bound(outcome['report'])
  refs.append(outcome['report'])

test=reports['operations']
before=reuse('operations.json')
keys=list(spec['history'])
assert len(keys)==17
for report in reports.values():
 assert report['status']=='PASS' and report['selected_final_live']==0 and report['query_allocate0']
for i,k in enumerate(keys,21):
 cert=spec['history'][k]
 assert '_W%d_'%i in cert['path'] and bound(cert)['status']
 assert test[k]['status']=='PASS' and test[k]==reports['repeat'][k]
 if k!='console_storage':assert test[k]==before[k]
 for key,value in test[k].items():
  if type(value)==bool:assert value,(k,key)
  if 'refusal' in key:assert value>0
gui,progress,menu,hud,console,death,window,grid,icons,page,shell,snap,craft,anvil,palette,owner,compact=[test[k] for k in keys]
def screen(row):
 assert row['status']=='PASS' and row.get('bindings_match',True)
 extras=('history_path','history_slots','history_text','draft_text','input_text','log_slots','log_text','popup_slots','popup_text')
 values=[v for k,v in row.items() if k.endswith('_bytes') or k in extras]
 assert min(values)>=0 and sum(values)==row['requested'],row
 return row['requested']
for item in (progress,hud,console,death,window,grid):
 for row in item.values():
  if isinstance(row,dict):screen(row)
for row in menu['cases']:
 assert row['retired'] and row['refusal_prefixes']>0 and row['dialog']['quit_dialog']
 assert screen(row['dialog'])>=screen(row['ready'])
assert {row['ready']['resume'] for row in menu['cases']}=={False,True} and menu['unknown_invocations']==0
assert progress['failure']['callback_present']==[True,True,False] and all(progress['save_folder_choice']['callback_present'])
assert not any(progress['working']['callback_present']) and progress['recovered']['bindings_match']
def context(row):
 assert row['status']=='PASS' and row['bindings_match'] and not row['listeners'] and not row['whole_context_complete']
 return sum(v for k,v in row.items() if k.endswith('_bytes'))
hot,cold=gui['ordinary_before_shutdown'],gui['ordinary_after_shutdown']
assert context(hot)-hot['context_bytes']-hot['router_bytes']-hot['renderer_bytes']==gui['observed_requests']
assert context(cold)<context(hot) and not cold['screen_attached'] and not cold['renderer_bytes']
assert cold['listener_bytes']==gui['cleared_listener_bytes']>0 and not cold['listeners']
def normalized(item):
 item=deepcopy(item)
 item['history_peak']-=item['loaded']['history_path']
 for k in ('loaded','visible','closed','popup'):
  row=item[k]
  row['requested']-=row.pop('history_path')
 return item
assert normalized(console)==normalized(before['console_storage'])
assert console['popup']['borrowed_log'] and console['popup']['popup_open'] and not console['closed']['popup_open']
assert grid['first']['widgets']<grid['second']['widgets']<grid['complete']['widgets']==grid['complete']['rows'] and grid['complete']['complete']
assert icons['rgba_bytes']>0 and page['snapshots_per_refresh']==1
assert snap['look']['heap']<snap['page']['heap']<snap['full']['heap']
for key in (craft['batch'],anvil['transaction']):assert key['recovery_independent'] and key['refusals']>0
assert craft['rows']['in_place_census_allocate0'] and craft['rows']['filtered_refusals']>0
for row in palette['prefixes'].values():assert row['refusals']>0 and row['peak']>=row['retained']>0
assert owner['opened_bytes']>owner['hidden_bytes']>owner['cold_bytes'] and owner['preview_bytes']>0
assert len(compact['viewport_cases'])==5 and compact['stale_releases_cancelled']>0

def phase_check(phase,contexts,domain,root):
 assert len(contexts)==domain['applications']==1
 c=contexts[0]
 assert domain['phase']==root['phase']==phase and root['joined'] and root['stable']
 game=phase=='in-game'
 ui=root['widget_callbacks']
 assert ui['supported'] and ui['context'] and ui['checked']==127 and ui['total']==sum(ui['bytes'])
 assert c['screen_attached']==ui['attached']==c['root_bound']==(not game) and c['renderer_bound']
 for k in ('context_bytes','router_bytes','renderer_bytes'):assert c[k]==hot[k]
 retained={}
 for i in [2,3,4,5,6,7,14]:
  k=keys[i]
  row=domain[k]
  retained[k]=screen(row)
  if i==7:
   assert not row['current'] and not retained[k]
   continue
  assert row['present']==(retained[k]>0)==(game if i!=2 else not game)
 for i,key in [(2,'menu'),(3,'hud'),(6,'window')]:
  assert ui[key]==domain[keys[i]]['callbacks']
 assert ui['total']==sum(domain[k]['callback_bytes'] for k in retained)==0
 assert ui['joined']==previous['phases'][phase]['callbacks']==root['action_storage']['additional']
 if game:
  assert domain[keys[4]]['borrowed_log'] and not domain[keys[4]]['visible']
  assert not domain[keys[5]]['visible'] and not domain[keys[14]]['visible']
  assert retained[keys[14]]==owner['cold_bytes'] and domain[keys[14]]['widgets']==owner['cold_widgets']
 return dict(context=context(c),screens=retained,screen_sum=sum(retained.values()),widget_callback_bytes=ui['total'],operation_extra_separate=ui['joined'])
phases={}
for phase in ('menu','in-game'):
 domain=reuse('flight-'+phase+'.json')
 root=reuse(phase+'.json')
 args=[[domain[keys[0]]],domain,root]
 phases[phase]=phase_check(phase,*args)
 for case in range(4):
  bad=deepcopy(args)
  if case==0:bad[0].append(bad[0][0])
  if case==1:del bad[1][keys[6]]
  if case==2:bad[2]['widget_callbacks']['window']+=1
  if case==3:bad[1][keys[3]]['requested']+=1
  try:phase_check(phase,*bad)
  except (AssertionError,KeyError):continue
  raise AssertionError(case)
result=dict(refs=refs,source=spec['source'],native_source=old['sha256'],phase_checks=phases,
            fixture_sections=keys,repeat_equal=True,negative_controls=8,context_buffers=gui['observed_requests'],
            after_shutdown_buffers=cold['listener_bytes']+cold['focus_bytes'],
            history_path_delta=console['loaded']['history_path']-before['console_storage']['loaded']['history_path'],
            hidden_palette=owner['hidden_bytes'],grid_widgets=grid['complete']['widgets'],viewport_cases=compact['viewport_cases'])
verification=dict(status='PASS_A09_GUI',result=result)
out=b/'verification.json'
if out.exists():assert read(out)==verification
else:save(out,verification)
print(verification['status'],phases)
