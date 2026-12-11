"""One frozen affected positive55 GL batch; no native-world or refusal replay."""
import json,os,runpy,shutil,subprocess,time
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_c07_frozen_run.py')))
R,D,H,read,write,ref,snapshot,validate=(ctx[k] for k in ('R','D','H','read','write','ref','snapshot','validate'))
B=H/'n14-m05-c07-remaining55-r1'
def arguments(spec):
    selector=spec['selector'];profile=spec['profile'];family=spec['family']
    if family in ('g02','legacy-enclosure'):return ['--column-record-native-writer',selector,profile,'-1']
    if family=='g03':return ['--focus-repair-lifecycle',selector.removeprefix('focus-'),profile,'-1']
    if family=='g04':return ['--relit-planner',selector.removeprefix('planner-'),profile,'-1']
    if family=='g05':
        kind,path=selector.removeprefix('gpu-').rsplit('-',1);return ['--relit-gpu-repair',kind,path,profile,'-1']
    if family=='trusted':return ['--relit-trusted-sticky',selector.removeprefix('trusted-sticky-'),profile,'-1']
    raise AssertionError('unregistered family '+family)
def main():
    tp=D/'S4_02_M05_C07_COORDINATOR15_DISPOSITIONS_2026_12_12.json';table=read(tp);specs=[x for x in table['rows'] if x['current_disposition'].startswith('PENDING')];assert len(specs)==55
    current=snapshot(R);prior=H/'n14-m05-c07-frozen-r1';reg=read(prior/'registration.json');assert reg['source']==current
    validate(read(prior/'release-provenance.json'),current,R/'bin/Cubatarium.exe')
    B.mkdir(exist_ok=False);exe=B/'tested-world_owned_storage_test.exe';shutil.copy2(prior/'tested-world_owned_storage_test.exe',exe)
    write(B/'registration.json',dict(contract=ref(D/'S4_02_M05_C07_REMAINING55_CONTRACT_2026_12_12.json'),membership=ref(tp),driver=ref(__file__),source=current,executable=ref(exe),cases=[dict(id=x['id'],family=x['family'],selector=x['selector'],profile=x['profile'],arguments=arguments(x)) for x in specs]))
    rows=[]
    for spec in specs:
        p=B/spec['id'];p.mkdir(exist_ok=False);raw=p/'raw.json';command=[str(exe),*arguments(spec),str(raw)]
        env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1' if spec['profile']=='flat' else '0'
        start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=1200)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        out=dict(command=command,pid=child.pid,environment={'CUBATARIUM_FORCE_CPU':env['CUBATARIUM_FORCE_CPU']},exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'outcome.json',out)
        v=read(raw) if raw.exists() else {};okay=code==0 and not timeout and v.get('status','').startswith('PASS') and 'exception' not in v and v.get('consumer',{}).get('complete') is True
        rows.append(dict(id=spec['id'],family=spec['family'],selector=spec['selector'],profile=spec['profile'],raw=ref(raw) if raw.exists() else None,outcome=ref(p/'outcome.json'),passed=okay));write(B/'checkpoint.json',dict(completed=len(rows),passed=sum(x['passed'] for x in rows),rows=rows));print(('PASS ' if okay else 'FAIL ')+spec['id']+' '+v.get('exception',''),flush=True)
        if not okay:break
    assert snapshot(R)==current and ref(exe)['sha256']==reg['unit_executable']['sha256']
    write(B/'summary.json',dict(status='PASS_CURRENT_SHARED_POSITIVES55_REQUIRES_NATIVE_SOURCE_JOIN' if len(rows)==55 and all(x['passed'] for x in rows) else 'FAIL_OR_INCOMPLETE_SHARED55',registration=ref(B/'registration.json'),rows=rows,C07_complete=False,M05_complete=False,N14_complete=False))
if __name__=='__main__':main()
