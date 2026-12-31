"""Serial current canonical verification of the exact affected B03 native57."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

R=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from engine_smoke_run import world_fingerprint
B=R/'build/desktop-msvc/s4-blockmerge-source/b05-c07-current-native57-r3'
H=B.parent
WORLD='122b3d40771a0042dfb84ac038a699f483acf79b5daed9456bcbe82b63d2570e'
CONFIG='b6cfe0701bcf00c2433cc0aaad85951fbe588abd24949fe59761d0369962fd93'
MANDATORY=['runtime','startup','observation','build_provenance','normal_shutdown','generation_shutdown','column_record_writers']


def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,x):Path(p).write_text(json.dumps(x,indent=2)+'\n',encoding='utf-8')
def ref(p):
    p=Path(p);x=p.read_bytes()
    return dict(path=str(p),sha256=hashlib.sha256(x).hexdigest(),bytes=len(x))


def main():
    batch=sys.argv[1]
    assert batch in ('physical25','gpu32')
    inputs=H/'b05-c07-predecessor-release-r1/native57-dependency-decisions.json'
    membership=read(inputs)['rows']
    assert len(membership)==len({x['id'] for x in membership})==57
    cases=[x for x in membership if (x['group']=='g05')==(batch=='gpu32')]
    assert len(cases)==(25 if batch=='physical25' else 32)
    source=R/'bin/worlds/EngineSmoke_N12Qualification_20261204_r1'
    config=R/'bin/config.json';original=config.read_bytes()
    assert ref(config)['sha256']==CONFIG and not (R/'bin/.engine-smoke.lock').exists()
    assert world_fingerprint(source)==WORLD and sum(p.is_file() for p in source.rglob('*'))==75
    record=read(R/'build/desktop-msvc/release-provenance.json')
    snapshot=source_snapshot(R)
    validate_record(record,snapshot,R/'bin/Cubatarium.exe')
    if not B.exists():
        B.mkdir()
        shutil.copy2(R/'bin/Cubatarium.exe',B/'tested-Cubatarium.exe')
        shutil.copy2(R/'build/desktop-msvc/release-provenance.json',B/'release-provenance.json')
        shutil.copy2(config,B/'config.original.json')
        write(B/'registration.json',dict(contract=ref(R/'docs/streaming/S4_02_B05_C07_NATIVE57_AFFECTED_CONTRACT_2026_12_11.json'),membership=ref(inputs),driver=ref(__file__),source=snapshot,executable=ref(B/'tested-Cubatarium.exe'),provenance=ref(B/'release-provenance.json')))
    registration=read(B/'registration.json')
    assert registration['driver']==ref(__file__) and registration['membership']==ref(inputs)
    assert registration['source']==snapshot
    validate_record(read(B/'release-provenance.json'),snapshot,B/'tested-Cubatarium.exe')
    assert (B/'config.original.json').read_bytes()==original
    assert batch=='gpu32'
    prior=H/'b05-c07-current-native57-r2'
    recovery=read(prior/'interruption-recovery.json')
    assert recovery['status']=='INTERRUPTED_GPU32_11_VERIFIED_CASES_21_PENDING'
    verifier=__import__('runpy').run_path(str(R/'docs/streaming/readers/b05_native57_verify.py'))
    verifier['evaluate'].__globals__['B']=prior
    old_record=read(prior/'release-provenance.json')
    assert old_record==record
    reused={}
    specs_by_id={x['id']:x for x in cases}
    for done in recovery['completed']:
        assert ref(done['qualification']['path'])==done['qualification']
        row=read(done['qualification']['path'])
        verifier['evaluate'](row,specs_by_id[row['id']],old_record)
        reused[row['id']]=row
    assert len(reused)==11
    rows=[]
    for spec in cases:
        if spec['id'] in reused:
            rows.append(reused[spec['id']]);print('REUSE '+spec['id'],flush=True);continue
        label=spec['id'];p=B/label
        assert not p.exists(),'Existing attempts require explicit analysis, not overwrite/replay: '+label
        p.mkdir();run=p/'run'
        assert source_snapshot(R)==snapshot and ref(R/'bin/Cubatarium.exe')['sha256']==record['exe_sha256']
        assert config.read_bytes()==original and not (R/'bin/.engine-smoke.lock').exists()
        payload=json.loads(original);payload['render']['lighting_mode']=spec['profile']
        config.write_bytes((json.dumps(payload,indent=2)+'\n').encode('utf-8'))
        command=[sys.executable,'-B','tools/engine_smoke_run.py','--world',source.name,'--artifacts',str(run),'--startup-only','--normal-shutdown','--probe-generation-shutdown','--probe-column-record-writers','--column-record-writer-case',spec['selector'],'--fixture-scene','open-sky-plane','--minimum-chunks','16','--render-distance','4','--fly-seconds','300','--idle-seconds','5','--stop-seconds','20','--process-timeout','220']
        if spec['profile']=='flat':command.append('--force-cpu-backends')
        env=os.environ.copy()
        for key in ('CUBA_TRACE_CHUNK','CUBA_TRACE_DIRTY_OWNER','CUBATARIUM_G03_ALLOCATION_DIAGNOSTIC','CUBATARIUM_RELIGHT_AUDIT','CUBA_WORLD_COLUMN_SOURCE_TRACE','CUBA_WORLD_COLUMN_SAVE_TRACE'):
            env.pop(key,None)
        print('RUN '+label,flush=True);start=time.monotonic();timeout=False
        try:
            with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
                child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr)
                try:code=child.wait(timeout=360)
                except subprocess.TimeoutExpired:
                    timeout=True
                    subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15)
                    code=child.wait(timeout=15)
        finally:
            config.write_bytes(original)
        outcome=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'))
        write(p/'process.json',outcome)
        paths=[run/'smoke-verdict.json',run/'record-writer-probe/report.json',run/'route.json']
        errors=[]
        smoke=probe=route={}
        if timeout or not all(x.exists() for x in paths):errors.append('missing native completion artifacts or wrapper timeout')
        else:
            smoke,probe,route=map(read,paths);components=smoke.get('components',{})
            errors+=['mandatory '+k for k in MANDATORY if components.get(k,{}).get('status')!='PASS']
            errors+=['unexpected component FAIL '+k for k,v in components.items() if v.get('status')=='FAIL']
            if components.get('runtime',{}).get('exit_code')!=0:errors.append('native runtime exit')
            if route.get('source_world_sha256')!=WORLD or route.get('exe_sha256')!=record['exe_sha256']:errors.append('route input/EXE identity')
            if probe.get('profile')!=spec['profile']:errors.append('physical profile')
            if spec['selector']!='settled' and probe.get('case')!=spec['selector']:errors.append('physical case')
            if not all(probe.get(k,{}).get('complete') is True for k in ('admission','repeat','consumer')):errors.append('physical operation/repeat/consumer')
            if code!={'UNTESTED':2,'PASS':0}.get(smoke.get('status')):errors.append('wrapper exit/verdict')
        restored=config.read_bytes()==original and world_fingerprint(source)==WORLD and not (R/'bin/.engine-smoke.lock').exists()
        write(p/'restoration.json',dict(status='PASS' if restored else 'FAIL',config=ref(config),source_world_sha256=world_fingerprint(source),lease_absent=not (R/'bin/.engine-smoke.lock').exists()))
        if not restored:errors.append('source/config restoration or lease')
        if source_snapshot(R)!=snapshot or ref(R/'bin/Cubatarium.exe')['sha256']!=record['exe_sha256']:errors.append('frozen source/EXE')
        row=dict(id=label,selector=spec['selector'],profile=spec['profile'],group=spec['group'],status='PASS_CURRENT_AFFECTED_NATIVE_CASE' if not errors else 'FAIL',errors=errors,process=ref(p/'process.json'),restoration=ref(p/'restoration.json'),artifacts=[ref(x) for x in paths if x.exists()],mandatory_components={k:smoke.get('components',{}).get(k) for k in MANDATORY},whole_smoke_status=smoke.get('status'))
        write(p/'qualification.json',row);rows.append(row)
        write(B/(batch+'-checkpoint.json'),dict(completed=len(rows),passed=sum(x['status'].startswith('PASS') for x in rows),last=label))
        print(row['status']+' '+label+' '+str(errors),flush=True)
        if errors:break
    okay=len(rows)==len(cases) and all(x['status']=='PASS_CURRENT_AFFECTED_NATIVE_CASE' for x in rows)
    write(B/(batch+'-summary.json'),dict(status='PASS_CURRENT_AFFECTED_NATIVE_BATCH' if okay else 'FAIL_OR_INCOMPLETE_BATCH',batch=batch,rows=rows,registration=ref(B/'registration.json'),C07_complete=False,C08_complete=False,B05_complete=False,full_S0_S6_complete=False))
    if okay:
        assert len(rows)==32 and not (prior/'gpu32-summary.json').exists()
        publication=dict(status='PASS_CURRENT_AFFECTED_NATIVE_BATCH',batch='gpu32',rows=rows,
            registration=ref(prior/'registration.json'),continuation_registration=ref(B/'registration.json'),
            interruption_recovery=ref(prior/'interruption-recovery.json'),reused_current_cases=11,new_current_cases=21,
            C07_complete=False,C08_complete=False,B05_complete=False,full_S0_S6_complete=False)
        write(prior/'gpu32-summary.json',publication)
    raise SystemExit(0 if okay else 2)


if __name__=='__main__':main()
