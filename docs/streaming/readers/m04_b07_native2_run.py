"""B07 current canonical Full/Flat execution, preserving original native57 gates."""
import copy
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import time

R=Path(__file__).resolve().parents[3]
base=runpy.run_path(str(Path(__file__).with_name('b05_native57_run.py')))
reader=runpy.run_path(str(Path(__file__).with_name('b05_native57_verify.py')))
read,write,ref=(base[k] for k in ('read','write','ref'))
snapshot,validate,world=(base[k] for k in ('source_snapshot','validate_record','world_fingerprint'))
B=R/'build/desktop-msvc/s4-blockmerge-source/m04-b07-native2-r1'
H=B.parent


def main():
    inputs=H/'b05-c07-predecessor-release-r1/native57-dependency-decisions.json'
    cases=[s for s in read(inputs)['rows'] if s['id'] in ('U34-g05-open-sky-consume-full','U35-g05-open-sky-consume-flat')]
    assert len(cases)==2 and {s['profile'] for s in cases}=={'full','flat'}
    config=R/'bin/config.json';original=config.read_bytes()
    source=R/'bin/worlds/EngineSmoke_N12Qualification_20261204_r1'
    assert ref(config)['sha256']==base['CONFIG'] and world(source)==base['WORLD']
    assert sum(p.is_file() for p in source.rglob('*'))==75
    assert not (R/'bin/.engine-smoke.lock').exists()
    current=snapshot(R);record=read(R/'build/desktop-msvc/release-provenance.json')
    validate(record,current,R/'bin/Cubatarium.exe')
    B.mkdir(exist_ok=False)
    for src,name in [(R/'bin/Cubatarium.exe','tested-Cubatarium.exe'),(R/'build/desktop-msvc/release-provenance.json','release-provenance.json'),(config,'config.original.json')]:shutil.copy2(src,B/name)
    write(B/'registration.json',dict(contract=ref(R/'docs/streaming/S4_02_M04_B07_FINAL14_CONTRACT_2026_12_11.json'),membership=ref(inputs),driver=ref(__file__),original_driver=ref(Path(__file__).with_name('b05_native57_run.py')),reader=ref(Path(__file__).with_name('b05_native57_verify.py')),source=current,executable=ref(B/'tested-Cubatarium.exe'),provenance=ref(B/'release-provenance.json'),selected_cases=cases))
    reader['evaluate'].__globals__['B']=B
    rows=[]
    for spec in cases:
        assert snapshot(R)==current and config.read_bytes()==original and not (R/'bin/.engine-smoke.lock').exists()
        p=B/spec['id'];p.mkdir();run=p/'run'
        payload=json.loads(original);payload['render']['lighting_mode']=spec['profile']
        command=[base['sys'].executable,'-B','tools/engine_smoke_run.py','--world',source.name,'--artifacts',str(run),'--startup-only','--normal-shutdown','--probe-generation-shutdown','--probe-column-record-writers','--column-record-writer-case',spec['selector'],'--fixture-scene','open-sky-plane','--minimum-chunks','16','--render-distance','4','--fly-seconds','300','--idle-seconds','5','--stop-seconds','20','--process-timeout','220']
        if spec['profile']=='flat':command.append('--force-cpu-backends')
        env=os.environ.copy()
        for key in ('CUBA_TRACE_CHUNK','CUBA_TRACE_DIRTY_OWNER','CUBATARIUM_G03_ALLOCATION_DIAGNOSTIC','CUBATARIUM_RELIGHT_AUDIT','CUBA_WORLD_COLUMN_SOURCE_TRACE','CUBA_WORLD_COLUMN_SAVE_TRACE'):env.pop(key,None)
        print('RUN '+spec['id'],flush=True);start=time.monotonic();timeout=False
        try:
            config.write_bytes((json.dumps(payload,indent=2)+'\n').encode('utf-8'))
            with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
                child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr)
                write(p/'running.json',dict(pid=child.pid,command=command))
                try:code=child.wait(timeout=360)
                except subprocess.TimeoutExpired:
                    timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        finally:config.write_bytes(original)
        write(p/'process.json',dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log')))
        paths=[run/'smoke-verdict.json',run/'record-writer-probe/report.json',run/'route.json']
        smoke,probe,route=map(read,paths)
        restored=config.read_bytes()==original and world(source)==base['WORLD'] and not (R/'bin/.engine-smoke.lock').exists()
        write(p/'restoration.json',dict(status='PASS' if restored else 'FAIL',config=ref(config),source_world_sha256=world(source),lease_absent=not (R/'bin/.engine-smoke.lock').exists()))
        row=dict(id=spec['id'],selector=spec['selector'],profile=spec['profile'],group=spec['group'],status='PASS_CURRENT_AFFECTED_NATIVE_CASE',errors=[],process=ref(p/'process.json'),restoration=ref(p/'restoration.json'),artifacts=[ref(x) for x in paths],mandatory_components={k:smoke['components'][k] for k in base['MANDATORY']},whole_smoke_status=smoke['status'])
        reader['evaluate'](row,spec,record)
        assert snapshot(R)==current
        validate(record,current,R/'bin/Cubatarium.exe')
        negatives=[]
        for key,value in [('profile','invalid'),('status','INCOMPLETE')]:
            bad=copy.deepcopy(row);bad[key]=value
            try:reader['evaluate'](bad,spec,record)
            except (AssertionError,KeyError,ValueError):negatives.append(key)
            else:raise AssertionError('reader accepted mutation '+key)
        write(p/'qualification.json',row);rows.append(row)
        write(B/'checkpoint.json',dict(completed=len(rows),passed=len(rows),last=spec['id'],negative_controls=negatives))
        print('PASS '+spec['id'],flush=True)
    write(B/'summary.json',dict(status='PASS_CURRENT_B07_FULL_FLAT_NATIVE2',rows=rows,registration=ref(B/'registration.json'),B07_complete=False,M04_complete=False,full_S0_S6_complete=False))


if __name__=='__main__':main()
