"""One actual source omission,exact restoration and final canonical Release."""
import hashlib,json,shutil,subprocess,sys,time
from pathlib import Path
R=Path(__file__).resolve().parents[3];H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'n14-m06-k02-relight-bound-control-r1'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,v):p.write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')
def ref(p):
    p=Path(p);b=p.read_bytes();return dict(path=str(p),bytes=len(b),sha256=hashlib.sha256(b).hexdigest())
def main():
    positive=read(H/'n14-m06-k02-relight-bound-r2/summary.json');source=read(positive['registration']['path'])['source'];assert source_snapshot(R)==source
    assert (H/'n14-m06-k02-relight-bound-r2/canonical-summary.json').exists();B.mkdir(exist_ok=False)
    target=R/'src/World/Streaming/WorldStreaming.cpp';original=target.read_bytes();before=b'out.reserved_predecessor=reservations.work_slots;';after=b'out.reserved_predecessor=0;'
    assert original.count(before)==1;control=original.replace(before,after)
    (B/'original.cpp').write_bytes(original);(B/'control.cpp').write_bytes(control)
    write(B/'registration.json',dict(source=source,contract=ref(R/'docs/streaming/S4_02_M06_K02_RELIGHT_BOUND_CONTROL_2026_12_12.json'),driver=ref(__file__),original=ref(B/'original.cpp'),control=ref(B/'control.cpp')))
    def run(command,label,frozen,expected=0,limit=1200):
        assert source_snapshot(R)==frozen;p=B/label;p.mkdir();start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=limit)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        out=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'outcome.json',out)
        assert source_snapshot(R)==frozen and code==expected and not timeout,(label,out);return p
    build=['cmake','--build','build/desktop-msvc','--config','Release','--target','world_owned_storage_test','--parallel','8']
    try:
        target.write_bytes(control);variant=source_snapshot(R);write(B/'control-source.json',variant)
        assert {p for p in set(source['files'])|set(variant['files']) if source['files'].get(p)!=variant['files'].get(p)}=={'src/World/Streaming/WorldStreaming.cpp'}
        print('BUILD Windows Release source omission',flush=True);run(build,'control-build',variant)
        exe=B/'control.exe';shutil.copy2(R/'build/desktop-msvc/Release/world_owned_storage_test.exe',exe)
        p=run([str(exe),'--column-relight-producer-bound',str(B/'control/raw.json')],'control',variant,1)
        raw=read(p/'raw.json');assert raw['status']=='FAIL' and raw['exception']=='preexisting work survives configured cap decrease'
        print('EXPECTED FAIL real retained-slot source omission',flush=True)
    finally:
        target.write_bytes(original);assert source_snapshot(R)==source
        write(B/'restoration.json',dict(exact_source_restored=True,source_sha256=source['sha256']))
    print('BUILD Windows Release exact restoration',flush=True);run(build,'restored-build',source)
    exe=B/'restored.exe';shutil.copy2(R/'build/desktop-msvc/Release/world_owned_storage_test.exe',exe)
    p=run([str(exe),'--column-relight-producer-bound',str(B/'restored/raw.json')],'restored',source)
    raw=read(p/'raw.json');assert raw['status'].startswith('PASS') and all(x['passed'] for x in raw['cases'])
    print('PASS restored actual producer source',flush=True)
    run([sys.executable,'-B','tools/release_build_with_provenance.py'],'canonical-build',source,0,2400)
    shutil.copy2(R/'build/desktop-msvc/release-provenance.json',B/'release-provenance.json');shutil.copy2(R/'bin/Cubatarium.exe',B/'tested-Cubatarium.exe')
    validate_record(read(B/'release-provenance.json'),source,B/'tested-Cubatarium.exe')
    write(B/'summary.json',dict(status='PASS_ACTUAL_SOURCE_OMISSION_AND_EXACT_RESTORATION',registration=ref(B/'registration.json'),control_source=ref(B/'control-source.json'),control=ref(B/'control/raw.json'),control_outcome=ref(B/'control/outcome.json'),control_executable=ref(B/'control.exe'),restored=ref(B/'restored/raw.json'),restored_outcome=ref(B/'restored/outcome.json'),restored_executable=ref(exe),provenance=ref(B/'release-provenance.json'),executable=ref(B/'tested-Cubatarium.exe'),canonical_outcome=ref(B/'canonical-build/outcome.json')))
if __name__=='__main__':main()
