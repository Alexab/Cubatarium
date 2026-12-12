from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k05-aggregate-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_M06_K05_AGGREGATE_2026_12_12.json'


import os,runpy
lib=d/'readers'
args=runpy.run_path(str(lib/'n14_m05_c07_remaining55_run.py'))['arguments']
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
spec=read(d/'S4_02_M06_K05_SHARED_2026_12_12.json')
prev=b.parent/'n14-m06-k05-syncworld-r1'
exe=prev/'tested-world_owned_storage_test.exe'
s=source_snapshot(r)
assert read(b/'registration.json')['source']==s and ref(exe) in read(prev/'verification.json')['references']
validate_record(read(b/'release-provenance.json'),s,r/'bin/Cubatarium.exe')
assert (b/'o37.json').exists() and not (r/'bin/.engine-smoke.lock').exists()
table=read(d/'S4_02_M05_C07_COORDINATOR15_DISPOSITIONS_2026_12_12.json')
out=b/'shared'
out.mkdir()
rows=[(x['id'],args(x),x['profile']=='flat') for x in table['rows'] if x['id'] in spec['run']]
assert len(rows)==50
rows.append(('recovery',['--column-coordinator-coverage-recovery-controls'],True))
for key,flags,cpu in rows:
    p=out/key
    p.mkdir()
    cmd=[str(exe),*flags,str(p/'raw.json')]
    force=str(int(cpu))
    with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
        result=subprocess.run(cmd,env=dict(os.environ,CUBATARIUM_FORCE_CPU=force),stdout=stdout,stderr=stderr,timeout=spec['timeout_per_route'])
    save(p/'outcome.json',dict(command=cmd,exit_code=result.returncode,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'),force_cpu=force))
    assert result.returncode==0 and read(p/'raw.json')['status'].startswith('PASS'),key
    print(key,flush=True)
assert s==source_snapshot(r)
