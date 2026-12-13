from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a09-owners-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A09_OWNERS_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)

import re,collections
certs=sorted(d.glob('S4_02_E12_W*CERTIFICATE*.json'))
provider=read(d/'S4_02_A10_PROVIDER_PROOF_METHOD_2026_12_11.json')
boundary=read(d/'S4_02_E12_W81_FLAT_SEARCH_PROVIDER_BOUNDARY_2026_11_30.json')
if not __debug__:raise RuntimeError('Assertions required')
assert source_snapshot(r)['sha256']==spec['source']
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head'] and read(prior)['A04_complete'] and read(prior)['clean']
for k in ('provider','boundary'):
 assert ref(Path(spec[k]['path']))==spec[k]
assert len(certs)==83 and [ref(f) for f in certs]==spec['certificates']
for k,link in spec['dependencies'].items():
 f=Path(link['path'])
 assert ref(f)==link and read(f)['status'].startswith('PASS')
 proof=read(f)['required_postcommit_witness']
 check=read(Path(proof['path']))
 assert check['status']==proof['status'] and check['clean'] and check[k+'_complete'] and check['receipt']==link
fast=d/'S4_02_E12_W83_FAST_GENERATION_EXIT_ACCEPTANCE_2026_11_30.json'
assert read(fast)['status']=='SCOPED_BUSY_GENERATION_FAST_EXIT_PASS_E12_OPEN'
assert boundary['status']=='SOURCE_BOUNDARY_LOCATED_PROVIDER_BYTES_OPEN'
# Use the actual MSVC installation from the configured CMake tree.
compilers=list((r/'build/desktop-msvc/CMakeFiles').glob('*/CMakeCXXCompiler.cmake'))
assert len(compilers)==1
compiler=Path(re.search(r'set\(CMAKE_CXX_COMPILER "([^"]+)"',compilers[0].read_text()).group(1))
assert compiler.is_file()
include=compiler.parents[3]/'include'
def sha(blob):return hashlib.sha256(blob).hexdigest()
cache={}
def inspect(key,target):
 path=r/key
 if '14.51.36231' in str(path) and path.parent.name=='include':
  path=include/path.name
 if path not in cache:
  if not path.is_file():cache[path]=None
  else:
   data=path.read_bytes()
   lf=data.replace(b'\r\n',b'\n')
   cache[path]=(sha(data),sha(lf),sha(lf.replace(b'\n',b'\r\n')))
 digests=cache[path]
 state='missing' if not digests else 'exact' if target==digests[0] else 'eol' if target in digests[1:] else 'changed'
 return dict(file=str(path),current=digests[0] if digests else None,recorded=target,state=state)
index={}
coverage=[n for start,end,_ in spec['groups'] for n in range(start,end+1)]
assert coverage==list(range(1,84))
for n,f in enumerate(certs,1):
 tag='W%02d'%n
 assert f.name.startswith('S4_02_E12_'+tag+'_')
 doc=read(f)
 assert 'PASS' in doc['status'] and doc['status'].endswith('E12_OPEN')
 links={}
 for kind in (['source_sha256_raw','dependency_sha256'] if n<=81 else ['evidence_sha256']):
  if not doc.get(kind):continue
  links[kind]={key:inspect(key,digest) for key,digest in doc[kind].items()}
 assert links
 index[tag]=dict(name=f.name[14:].split('_CERTIFICATE')[0],scope=doc.get('scope') or doc.get('summary'),status=doc['status'],group=next(label for start,end,label in spec['groups'] if start<=n<=end),links=links)
obligations=provider['original_measurement_obligation_map']
assert len(obligations)==len({(o['source'],o['pointer']) for o in obligations})==14
domains={q['id'] for q in provider['rows']}
for item in obligations:
 j=read(r/item['source'])
 assert j['remaining_measurements'][int(item['pointer'].split('/')[-1])]==item['original_text']
 assert item['proof_domains'] and set(item['proof_domains'])<=domains
summary={}
for kind in ['source_sha256_raw','dependency_sha256','evidence_sha256']:
 distinct={row['file']:row['state'] for item in index.values() for row in item['links'].get(kind,{}).values()}
 summary[kind]=dict(collections.Counter(distinct.values()))

groups=[["W01-W03","weak-shell actual-tls noise-storage runtime-inline glog-source","A03 thread factors and A04 preflight. Reconcile current inline diagnostics and peak lifetime separately."],["W04","logger glog-resources glog-source","Reproduce cold adapter failure and retry. Resolve cold and retained setup, cleaner, site and utility lifetimes and historical main 30344 against actual usage. CRT internals P_ALLOCATOR."],["W05-W09","allocator-owner control-refusal owner-census owner-graph worker-threads returned-controls producer-retirement","Join returned control owners and worker allocations with actual admission and drain. Keep mirrors out of ordinary requested bytes."],["W10-W12","pipeline-storage name-storage engine-tls","Join current worker text, names and TLS lifetime including launch, worker replacement and release. A10 owns provider slot and stack backing."],["W13-W15","worldowned member-callbacks root-storage actions operations whole","Map live world and callback aliases to A04 and application operations. Keep escaped and transient candidates separately visible."],["W16-W20","io-owners","Confirm save, IO thread, codec scratch, old/current and drain lifetimes against A07. Platform runtime allocation remains in A10."],["W21-W37","operations","Reconcile shared GUI context, overlays, icons and callbacks. Keep transient frame and upload ownership in W59-W71."],["W38-W50","operations","Include cold visual cache and status catalog construction, renderer scratch, actor appearance/pose, fallback graphics, warmed equipment/viewmodel and enabled foot diagnostics. Require real native route evidence."],["W51-W57","","Separate executable owner declarations and registered thread start/retirement from allocator, CRT, thread and platform internals. No file enumeration."],["W58","","A10 P_DRIVER and P_MATCHED_TOTALS. Provider budget is not an engine allocation."],["W59-W71","operations","Map every required actual transient GL/GUI/upload/readback owner, borrowed identities, old/current framebuffer and retirement. Keep logical descriptions distinct from physical driver retention."],["W72-W81","","A10 retains provider, thread and phase attribution. A09 tracks engine bindings, encoding scratch and indirect slot owners. W81 finite stop."],["W82-W83","normal-shutdown","Use current normal exit and accepted fast-exit evidence within scope. Reconcile retained scheduler and generation pairs to retirement, distinguish process exit."]]
targets=set(spec['commands'])-{'units'}|set(spec['reused'])
assert {k for label,tests,scope in groups for k in tests.split()}==targets
assert len(groups)==len(spec['groups'])
for (first,last,title),(label,tests,scope) in zip(spec['groups'],groups):
 assert label==('W%02d'%first if first==last else 'W%02d-W%02d'%(first,last))
 for i in range(first,last+1):
  row=index['W%02d'%i]
  row.update(associated_runs=tests.split(),required_join=scope,aggregate='OPEN')
for k,f in spec['reused'].items():
 path=Path(f['path'])
 assert ref(path)==f and read(path)['status'].startswith('PASS')
 assert read(path.parent/'registration.json')['source']['sha256']==spec['source']
 assert read(path.parent/(k+'.outcome.json'))['exit_code']==0
assert len(spec['commands'])==22
outcomes={}
for k,cmd in spec['commands'].items():
 f=b/(k+'.outcome.json')
 j=read(f)
 assert j['command']==cmd and 0<j['seconds']<=spec['timeout_seconds'][k] and j['exit_code']==0,k
 assert j['log']==ref(b/(k+'.log'))
 outcomes[k]=ref(f)
 if k=='units':continue
 assert j['exe']==ref(Path(cmd[0]))
 if j['report']:
  out=b/(k+'.json')
  assert j['report']==ref(out)
  report=read(out)
  assert report['status'].startswith('PASS'),k
 else:
  assert k in ('actual-tls','normal-shutdown')
  log=(b/(k+'.log')).read_text(errors='replace')
  if k=='actual-tls':assert 'weak_catalog_payloads_retired=1 constructor_refusal_retry=1 final_credits=0' in log
  else:assert 'NormalShutdownTest: PASS' in log

result=dict(source=spec['source'],summary=summary,compiler=str(compiler),groups=groups,outcomes=outcomes,reused=spec['reused'],history=ref(fast),W46_warmed=read(certs[45])['native_warmed_legacy_cache'],measurement_map=obligations)
out=b/'verification.json'
report=dict(status='PASS_A09_INDEX_AND_SCOPED_RUNS',result=result,index=index)
if out.exists():assert read(out)==report
else:save(out,report)
print(report['status'],len(index),len(outcomes)-1,len(spec['reused']),summary)
