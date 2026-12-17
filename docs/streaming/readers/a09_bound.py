from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a09-bound-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A09_BOUND_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
if not __debug__:raise RuntimeError('requires assertions')
from engine_build_provenance import validate_record
from engine_smoke_run import world_fingerprint
def state():
 return dict(source=source_snapshot(r),config=ref(r/'bin/config.json'),source_world_sha256=world_fingerprint(r/spec['world']))
reg=dict(contract=ref(contract),**state())
assert reg['config']==spec['config'] and reg['source_world_sha256']==spec['source_world_sha256']
assert read(b/'registration.json')==reg
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A09_PRUNE'
refs=[ref(b/'registration.json'),ref(b/'release-provenance.json')]
record=read(b/'release-provenance.json')
assert record==read(r/'build/desktop-msvc/release-provenance.json')
validate_record(record,reg['source'],r/'bin/Cubatarium.exe')
assert record['git_sha']==spec['head'] and record['command']=='cmake --build build/desktop-msvc --config Release --target Cubatarium --parallel 8'.split()
times={}
for name in ['desktop','lease']:
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==spec['commands'][name] and 0<q['seconds']<=spec['timeout_seconds'][name]
 for k in ['source','config','source_world_sha256']:assert q[k]==reg[k]
 if name=='desktop':assert q['exit_code']==0 and 'Release provenance:' in (b/'desktop.log').read_text(errors='replace')
 times[name]=q['seconds']
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
root=b/'lease'
smoke=root/'smoke-verdict.json'
v=read(smoke)
assert (v['status'],q['exit_code']) in [('PASS',0),('UNTESTED',2)]
components=v['components']
for k in 'runtime startup observation normal_shutdown generation_shutdown build_provenance'.split():
 assert components[k]['status']=='PASS',k
assert components['runtime']['exit_code']==0 and components['build_provenance']['record_sha256']==refs[1]['sha256']
assert {k for k,x in components.items() if x['status']=='UNTESTED'} <= {'route','inspection','visual','fixture_opaque_depth','performance'}
assert all(x['status'] in ('PASS','UNTESTED') for x in components.values())
refs.extend(ref(x) for x in [smoke,root/'flight_sim_report.json'])
assert spec['env']=={'CUBA_CATALOG_ROOT_SOURCE':str(b/'roots')}
phases={}
for phase in ('menu','in-game'):
 path=b/'roots'/(phase+'.json')
 a=read(path)
 refs.append(ref(path))
 assert a['entrypoint']=='flight' and a['phase']==phase
 assert a['valid'] and a['stable'] and a['launcher'] and a['joined']
 assert a['worlds']==a['member_worlds']>0 and a['resources']==a['member_resources']>=6
 assert a['catalogs']>0 and not a['whole_supported']
 if phase=='in-game':assert a['active']==3 and a['workers']>0
 assert a['controls']==dict.fromkeys('builtin active_once missing_rejected wrong_rejected ambiguous_rejected mismatch_rejected retained_once released'.split(),True)
 t=a['threads']
 assert t['checks']==dict.fromkeys('nested worker overlap retired joined changed missing detached overflow uncovered partial'.split(),True)
 assert t['callers']==1 and t['workers']==a['workers']+t['extra'] and t['extra']>=0
 n=t['callers']+t['workers']
 assert t['readers']==7*n and t['pins']==4*n and t['names']==n
 assert t['copies']==4*a['worlds']+6*n+2*t['shared']+2*(3*t['coop']+t['locals'])
 assert len(t['weak_sizes'])==6 and min(t['weak_sizes'])>0 and t['weak_bytes']==n*sum(t['weak_sizes'])
 phases[phase]=a

def checked(x):
 path=Path(x['path'])
 assert ref(path)==x,path
 refs.append(x)
 return read(path)

threads,mapping,profile,owners,sites,text_receipt,prune=map(checked,spec['refs'])
for card,receipt in zip([threads,mapping,profile,owners,sites,text_receipt,prune],spec['refs'],strict=True):
 witness=card['required_postcommit_witness']
 actual=checked(ref(Path(witness['path'])))
 assert actual['status']==witness['status'] and actual['receipt']==receipt
weak,noise,inline,warm,message,config=map(checked,spec['inputs'])
assert all(k['status']=='PASS' for k in (weak,noise,inline,warm,message,config))
assert weak['last_weak_cross_thread_final0'] and weak['aliases_keep_same_six_blocks']
assert not weak['final_bytes'] and not noise['final_bytes'] and not warm['final_bytes']
assert noise['golden_digest']==noise['digest'] and all(row['pass'] for row in noise['boundaries'])
assert inline['whole_parent_once'] and inline['e11_readers_once']
assert all(row['pass'] for row in message['cases']) and len(message['cases'])==6
assert config['shutdown_allocates0_final0'] and config['exact_retained_delta']
assert len(text_receipt['result']['rows'])==10 and prune['result']['retained_slots']==50
assert prune['result']['incoming_slots']==1 and prune['result']['text_launches']==15
site=sites['result']['profile']
other_static=sum(site['optional_units_reserved_once'].values())
assert other_static==3543 and inline['widths'][0]==site['adapter_already_in_W03']==82
assert set((z['map_inline'],z['peak_upper']) for z in noise['boundaries'])=={(64,4311142)}
per_weak=sum(weak['layout_requests'])
assert per_weak==weak['per_thread_shell_upper']==1336
def bound(row,n):
 assert row['seats']==n and row['shells']==per_weak*n
 assert row['controls']==[True]*4
 widths=row['widths']
 assert widths==inline['widths'] and widths[6]==inline['pipeline_whole']
 msg=row['messages']
 assert msg==message['layout']
 assert row['message_requests']==64+n*48
 named=msg[4]+msg[7]+sum(widths[:6])+n*(msg[2]+msg[3]+sum(widths[6:]))
 assert row['independent']==named and row['shared_reader']==named-widths[8]==named-160
 c=row['resources']
 assert len(c)==32 and c[0]==c[31]==1 and c[22]==0
 assert c[6]==config['full'][6]==496 and c[26]==9
 assert c[13]==c[14]==c[9]==c[10]==0
 assert c[16]==9+c[8]*3+c[11] and c[17]==c[21]+c[24]+c[25]
 assert c[7]==c[8]*c[1]+c[17]+c[18]+c[19]+(c[5] if c[11] else 0)
 cap=row['username_capacity']
 assert 15<=cap<2**63-40
 user=0 if cap==15 else cap+1+39*(cap+1>=4096)
 w02=n*64
 all_named=named+w02+c[6]+other_static
 return dict(registered=n,epoch=row['epoch'],static_once=msg[4]+msg[7]+sum(widths[:6])+c[6]+other_static,
             per_seat_inline=msg[2]+msg[3]+sum(widths[6:])+64,standalone_named=all_named,
             additional_named_if_E11_caller_included=all_named-160,
             expired_weak_upper=row['shells'],noise_all_seats_upper=n*4311142,
             single_message_per_seat_upper=row['message_requests'],
             config_retained=c[7],username_backing=user,selected_config_and_username=c[7]+user)

table={}
for phase,a in phases.items():
 t=a['threads']
 member=a['member_projection']
 n=t['workers']+t['callers']
 assert member['thread_count']==n and member['thread_weak']==t['weak_bytes']
 assert member['slots'][5]==11*n and not member['whole'] and member['reject_stale']
 assert t['weak_sizes']==weak['layout_requests']
 snapshots=t['registered']
 assert snapshots['entry']['epoch']==member['thread_epoch']
 rows={k:bound(snapshots[k],n+(2 if k=='overlap' else 0)) for k in ('entry','overlap','retired')}
 original,overlap,retired=rows.values()
 assert original['epoch']<overlap['epoch']<retired['epoch']
 assert all(original[k]==retired[k] for k in original if k!='epoch')
 assert overlap['standalone_named']-original['standalone_named']==2*original['per_seat_inline']
 assert overlap['expired_weak_upper']-original['expired_weak_upper']==2*per_weak
 table[phase]=rows

def trace(name):
 path=b/'roots'/(name+'.txt')
 refs.append(ref(path))
 return [[int(value) for value in line.split()] for line in path.read_text().splitlines()]

bootstrap=trace('owner-domain')
assert bootstrap and all(len(row)==21 and row[1]==1 and row[10]==1 for row in bootstrap)
for row in bootstrap:
 assert row[7]+row[8]+row[9]+row[10]==row[12] and row[11]==per_weak*row[12]
profiles=trace('rebuild-profile')
assert profiles and profiles[0][:3]==profile['result']['checks']['lease']['profiles'][0][:3]
assert all(row[0:2]==[262143,511] and row[9]==1 and row[11]==262143 for row in profiles)
for path in ('src/App/CatalogApplyEntry.h','src/WorldGen/Core/CatalogStorageCensus.h','src/Core/Jobs/JobThreadPool.cpp',
             'src/WorldGen/Core/Noise.cpp','src/WorldGen/Core/PipelineOwnerKey.h','src/App/Platform/Log.cpp'):
 refs.append(ref(r/path))
assert 'p.weakBytes!=weak.requested_upper' in (r/'src/App/CatalogApplyEntry.h').read_text(encoding='utf-8-sig')
assert 'Bytes(Result.object_bytes,Result.calling_thread_inline_bytes)' in (r/'src/WorldGen/Core/CatalogStorageCensus.h').read_text(encoding='utf-8-sig')
result=dict(times=times,executable=ref(r/'bin/Cubatarium.exe'),source=reg['source']['sha256'],smoke=v['status'],
 untested=[k for k,x in components.items() if x['status']=='UNTESTED'],phases=table,bootstrap=bootstrap,profiles=profiles,
 rows=[
 ['W01','Six coallocations per registered seat at most after payload retirement. A04 compares the same upper. Add expired shells once outside live catalog payloads.'],
 ['W02','Raw message and noise TLS per seat. All-seat cache peak and single-message requests are separate conditional scenarios. No assumption of an eight-thread process.'],
 ['W03','Whole pipeline holder once. Deduct one 160-byte reader only when composing with the E11 calling-thread census. Diagnostic and provider roots outside the compiled layout remain separate.'],
 ['W04','Count adapter, cleaner and flags once. Current directory/flag backing retained across phases. Startup path selection retires before directory swap, old flag survives until success. No absolute input-length limit inferred.']],
 remaining=['Noncatalog threads, replacement outside observed epochs, launch/stack/provider backing and additional diagnostic cells.',
 'Nested message profile and dynamic launch/history inputs outside tested cases. Retained snapshots are not peak bounds.',
 'W05-W83 and A10 platform totals remain separate. No aggregate process or S6 verdict.'])
verdict=dict(status='PASS_A09_BOUND',result=result,refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==verdict
else:save(out,verdict)
print(verdict['status'],times,result['smoke'],result['untested'])
